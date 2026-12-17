package tts

import (
	"context"
	"crypto/sha1"
	"encoding/hex"
	"errors"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
)

// VoiceManager resolves NPC voice assignments, synthesizes speech with multi-provider failover,
// manages custom .wav clones / cloud IDs, and caches preview WAV files. Zero Windows SAPI.
type VoiceManager struct {
	store        *memory.Store
	pool         *pool.Pool
	customDir    string
	previewsDir  string
	gemini       *GeminiTTSClient
	eleven       *ElevenLabsClient
	inworld      *InworldClient
	openaiCompat *OpenAICompatTTSClient
	piper        *PiperClient
	edge         *EdgeNeuralClient

	primaryTimeout time.Duration
	edgeTimeout    time.Duration

	diagMu       sync.RWMutex
	lastProvider string
	lastError    string
	lastErrorAt  int64
	okCount      int64
	errCount     int64
}

func NewVoiceManager(store *memory.Store, p *pool.Pool, dataDir string) *VoiceManager {
	cDir := filepath.Join(dataDir, "voices", "custom")
	pDir := filepath.Join(dataDir, "voices", "previews")
	_ = os.MkdirAll(cDir, 0o755)
	_ = os.MkdirAll(pDir, 0o755)
	return &VoiceManager{
		store:        store,
		pool:         p,
		customDir:    cDir,
		previewsDir:  pDir,
		gemini:       NewGeminiTTSClient(),
		eleven:       NewElevenLabsClient(),
		inworld:      NewInworldClient(),
		openaiCompat: NewOpenAICompatTTSClient(),
		piper:          NewPiperClient(),
		edge:           NewEdgeNeuralClient(),
		primaryTimeout: 10 * time.Second,
		edgeTimeout:    6 * time.Second,
	}
}

// SetTimeoutsForTest overrides TTS timeouts for deterministic unit testing.
func (vm *VoiceManager) SetTimeoutsForTest(primary, edge time.Duration) {
	if primary > 0 {
		vm.primaryTimeout = primary
	}
	if edge > 0 {
		vm.edgeTimeout = edge
	}
}

// SetEdgeBaseURLForTest redirects EdgeNeuralClient WebSocket dials to a test server.
func (vm *VoiceManager) SetEdgeBaseURLForTest(baseURL string) {
	vm.edge.SetBaseURLForTest(baseURL)
}

func (vm *VoiceManager) CustomDir() string {
	return vm.customDir
}

func (vm *VoiceManager) isProviderReady(provID string) bool {
	if provID == "edge_tts" {
		if blocked, _ := vm.edge.IsBlocked(); blocked {
			return false
		}
	}
	return len(vm.pool.CandidatesForProvider(provID, "")) > 0
}

func isOfflineLocalTTSProvider(provID string) bool {
	switch provID {
	case "kokoro", "piper", "chatterbox", "qwen3_tts", "f5_tts", "orpheus_tts", "pocket_tts":
		return true
	default:
		return false
	}
}

// ListReadyVoices returns only voices whose provider is currently configured & online
// (never exposing unconfigured offline local TTS voices like kokoro/piper unless their local server responds HTTP 200).
func (vm *VoiceManager) ListReadyVoices() []memory.VoiceProfile {
	voices, err := vm.store.ListVoices()
	if err != nil || len(voices) == 0 {
		return nil
	}
	ready := make([]memory.VoiceProfile, 0, len(voices))
	for _, v := range voices {
		if vm.isProviderReady(v.Provider) {
			ready = append(ready, v)
		}
	}
	if len(ready) > 0 {
		return ready
	}
	// If no provider has keys yet and edge_tts is blocked, expose non-offline cloud/edge templates rather than dead local servers
	fallback := make([]memory.VoiceProfile, 0, len(voices))
	for _, v := range voices {
		if !isOfflineLocalTTSProvider(v.Provider) {
			fallback = append(fallback, v)
		}
	}
	return fallback
}

func (vm *VoiceManager) StatusSnapshot() map[string]any {
	edgeBlocked, edgeErr := vm.edge.IsBlocked()
	ready := vm.ListReadyVoices()
	vm.diagMu.RLock()
	defer vm.diagMu.RUnlock()
	return map[string]any{
		"ready_voice_count": len(ready),
		"gemini_ready":      vm.isProviderReady("gemini"),
		"edge_blocked":      edgeBlocked,
		"edge_error":        edgeErr,
		"last_provider":     vm.lastProvider,
		"last_error":        vm.lastError,
		"last_error_at":     vm.lastErrorAt,
		"success_count":     vm.okCount,
		"error_count":       vm.errCount,
	}
}

func (vm *VoiceManager) recordSuccess(provID string) {
	vm.diagMu.Lock()
	vm.lastProvider = provID
	vm.lastError = ""
	vm.okCount++
	vm.diagMu.Unlock()
}

func (vm *VoiceManager) recordError(errMsg string) {
	vm.diagMu.Lock()
	vm.lastError = errMsg
	vm.lastErrorAt = time.Now().UnixMilli()
	vm.errCount++
	vm.diagMu.Unlock()
}

func normalizeNPCGender(g string) string {
	switch strings.ToLower(strings.TrimSpace(g)) {
	case "female", "f", "mulher":
		return "female"
	default:
		return "male"
	}
}

func genderMatches(voiceGender, npcGender string) bool {
	vg := strings.ToLower(strings.TrimSpace(voiceGender))
	return vg == "" || vg == "any" || vg == npcGender
}

// EnsureVoiceForNPC deterministically assigns a healthy, gender-matched PT-BR neural voice to an NPC.
// Never assigns unconfigured offline providers (kokoro/piper/etc.), and automatically upgrades default edge_* voices
// to gender-matched Gemini TTS voices (Puck/Charon/Fenrir for men; Zephyr/Kore/Aoede for women) when Gemini is ready.
func (vm *VoiceManager) EnsureVoiceForNPC(npc *memory.NPC) (memory.VoiceProfile, error) {
	npcGender := normalizeNPCGender(npc.Gender)
	geminiReady := vm.isProviderReady("gemini")

	if npc.VoiceProfileID != "" {
		if vp, err := vm.store.GetVoice(npc.VoiceProfileID); err == nil {
			providerOK := vm.isProviderReady(vp.Provider)
			genderOK := vp.IsCustom || genderMatches(vp.Gender, npcGender)
			shouldUpgradeEdge := geminiReady && !vp.IsCustom && vp.Provider == "edge_tts"
			if providerOK && genderOK && !shouldUpgradeEdge {
				return vp, nil
			}
		}
	}

	ready := vm.ListReadyVoices()
	if len(ready) == 0 {
		if npcGender == "female" {
			return memory.VoiceProfile{ID: "gemini_zephyr", Provider: "gemini", ProviderVoiceID: "Zephyr", Gender: "female"}, nil
		}
		return memory.VoiceProfile{ID: "gemini_puck", Provider: "gemini", ProviderVoiceID: "Puck", Gender: "male"}, nil
	}

	// Prefer active cloud key providers (Gemini, ElevenLabs, Inworld, OpenAI) over keyless Edge TTS
	var cloudPool, edgePool []memory.VoiceProfile
	for _, v := range ready {
		if !genderMatches(v.Gender, npcGender) {
			continue
		}
		if v.Provider == "edge_tts" {
			edgePool = append(edgePool, v)
		} else {
			cloudPool = append(cloudPool, v)
		}
	}

	candidates := cloudPool
	if len(candidates) == 0 {
		candidates = edgePool
	}
	if len(candidates) == 0 {
		candidates = ready
	}

	h := sha1.Sum([]byte(npc.SignatureHash + "|" + npc.ID + "|" + npcGender))
	idx := int(h[0]) % len(candidates)
	chosen := candidates[idx]
	npc.VoiceProfileID = chosen.ID
	if npc.ID != "" {
		_ = vm.store.SetNPCVoice(npc.ID, chosen.ID)
	}
	return chosen, nil
}

func fallbackVoiceForProvider(provID, gender string) (string, string) {
	isFemale := normalizeNPCGender(gender) == "female"
	switch provID {
	case "gemini":
		if isFemale {
			return "Zephyr", "Fale em português do Brasil natural, claro e expressivo."
		}
		return "Puck", "Fale em português do Brasil natural, firme e coloquial."
	case "openai":
		if isFemale {
			return "nova", ""
		}
		return "onyx", ""
	case "edge_tts":
		if isFemale {
			return "pt-BR-FranciscaNeural", ""
		}
		return "pt-BR-AntonioNeural", ""
	case "kokoro":
		if isFemale {
			return "pf_dora", ""
		}
		return "pm_alex", ""
	case "piper":
		return "pt_BR-faber-medium", ""
	default:
		return "", ""
	}
}

// SynthesizeForVoice synthesizes text using the NPC's assigned voice, falling back smoothly across active providers
// while strictly preserving the NPC's real gender (male/female).
func (vm *VoiceManager) SynthesizeForVoice(ctx context.Context, vp memory.VoiceProfile, text, emotion string) (SynthResult, error) {
	req := SynthRequest{
		Text:        text,
		VoiceID:     vp.ProviderVoiceID,
		StylePrompt: vp.StylePrompt,
		Emotion:     emotion,
		CloneWav:    vp.CloneWavDir,
	}

	tried := make(map[string]bool)
	var errs []string

	tryCand := func(cand pool.RouteCandidate, r SynthRequest) (SynthResult, bool) {
		if ctx.Err() != nil {
			return SynthResult{}, false
		}
		keyTag := cand.Provider.ID + "|" + cand.Model + "|" + strconv.FormatInt(cand.KeyID, 10)
		if tried[keyTag] {
			return SynthResult{}, false
		}
		tried[keyTag] = true

		budget := vm.primaryTimeout
		if cand.Provider.ID == "edge_tts" {
			budget = vm.edgeTimeout
		}
		if budget <= 0 {
			budget = 10 * time.Second
		}
		subCtx, cancel := context.WithTimeout(ctx, budget)
		t0 := time.Now()
		pcm, err := vm.invokeProvider(subCtx, cand, r)
		cancel()
		if err == nil && len(pcm) > 0 {
			lat := time.Since(t0).Milliseconds()
			vm.pool.ReportSuccess(cand.KeyID, lat)
			vm.recordSuccess(cand.Provider.ID)
			return SynthResult{PCM24kMono: pcm, ProviderID: cand.Provider.ID, VoiceID: r.VoiceID, LatencyMs: lat}, true
		}
		reportTTSError(vm.pool, cand.KeyID, err)
		if err != nil {
			errs = append(errs, cand.Provider.ID+": "+trimDiagErr(err.Error()))
		}
		return SynthResult{}, false
	}

	// 1. Try primary voice's provider across all its pool keys (strict primaryTimeout)
	for _, cand := range vm.pool.CandidatesForProvider(vp.Provider, "") {
		if res, ok := tryCand(cand, req); ok {
			return res, nil
		}
	}

	// 2. Try configured tts_primary & tts_fallback role candidates with gender-matched voice IDs
	edgeAttempted := false
	for _, role := range []string{"tts_primary", "tts_fallback"} {
		for _, cand := range vm.pool.CandidatesForRole(role) {
			if cand.Provider.ID == "edge_tts" {
				edgeAttempted = true
			}
			fbReq := req
			vid, style := fallbackVoiceForProvider(cand.Provider.ID, vp.Gender)
			if vid != "" {
				fbReq.VoiceID = vid
			}
			if fbReq.StylePrompt == "" && style != "" {
				fbReq.StylePrompt = style
			}
			if res, ok := tryCand(cand, fbReq); ok {
				return res, nil
			}
		}
	}

	// 3. Guaranteed Edge Neural TTS fallback (6s timeout) even if DB role routing lacked edge_tts
	if !edgeAttempted && ctx.Err() == nil {
		if blocked, msg := vm.edge.IsBlocked(); !blocked {
			vid, _ := fallbackVoiceForProvider("edge_tts", vp.Gender)
			eReq := req
			eReq.VoiceID = vid
			eCtx, eCancel := context.WithTimeout(ctx, vm.edgeTimeout)
			t0 := time.Now()
			pcm, err := vm.edge.Synthesize(eCtx, eReq)
			eCancel()
			if err == nil && len(pcm) > 0 {
				lat := time.Since(t0).Milliseconds()
				vm.recordSuccess("edge_tts")
				return SynthResult{PCM24kMono: pcm, ProviderID: "edge_tts", VoiceID: vid, LatencyMs: lat}, nil
			}
			if err != nil {
				errs = append(errs, "edge_tts: "+trimDiagErr(err.Error()))
			}
		} else if msg != "" {
			errs = append(errs, "edge_tts: "+trimDiagErr(msg))
		}
	}

	msg := "nenhum provedor TTS ativo (adicione chave Gemini/OpenAI/ElevenLabs em http://127.0.0.1:8787)"
	if len(errs) > 0 {
		msg = strings.Join(errs, " | ")
	}
	vm.recordError(msg)
	return SynthResult{}, errors.New(msg)
}

// PreviewVoice generates WAV audio bytes for listening in the HUD / Dashboard.
func (vm *VoiceManager) PreviewVoice(ctx context.Context, voiceID, sampleText string) ([]byte, error) {
	vp, err := vm.store.GetVoice(voiceID)
	if err != nil {
		return nil, err
	}
	if strings.TrimSpace(sampleText) == "" {
		sampleText = fmt.Sprintf("E aí, tudo certo por Leonida? Aqui quem fala é %s.", vp.DisplayName)
	}
	res, err := vm.SynthesizeForVoice(ctx, vp, sampleText, "neutro")
	if err != nil {
		return nil, err
	}
	wav := WrapPCM24kMonoAsWAV(res.PCM24kMono)
	outName := fmt.Sprintf("%s_%s.wav", vp.ID, hex.EncodeToString([]byte(sampleText)[:min(4, len(sampleText))]))
	outPath := filepath.Join(vm.previewsDir, outName)
	_ = os.WriteFile(outPath, wav, 0o644)
	return wav, nil
}

func (vm *VoiceManager) invokeProvider(ctx context.Context, cand pool.RouteCandidate, req SynthRequest) ([]byte, error) {
	switch cand.Provider.ID {
	case "gemini":
		return vm.gemini.Synthesize(ctx, cand.Provider.BaseURL, cand.PlainKey, cand.Model, req)
	case "elevenlabs":
		return vm.eleven.Synthesize(ctx, cand.Provider.BaseURL, cand.PlainKey, cand.Model, req)
	case "inworld":
		return vm.inworld.Synthesize(ctx, cand.Provider.BaseURL, cand.PlainKey, cand.Model, req)
	case "piper":
		return vm.piper.Synthesize(ctx, cand.Provider.BaseURL, req)
	case "edge_tts":
		return vm.edge.Synthesize(ctx, req)
	default:
		// OpenAI TTS, Kokoro-FastAPI, Chatterbox, Qwen3-TTS, F5-TTS, Orpheus-TTS, PocketTTS
		return vm.openaiCompat.Synthesize(ctx, cand.Provider.ID, cand.Provider.BaseURL, cand.PlainKey, cand.Model, req)
	}
}

func reportTTSError(p *pool.Pool, keyID int64, err error) {
	if err == nil || keyID <= 0 {
		return
	}
	var pe *ProviderError
	if errors.As(err, &pe) {
		p.ReportFailure(keyID, pe.StatusCode, http.Header(pe.Headers), pe.Message)
		return
	}
	p.ReportFailure(keyID, 0, nil, err.Error())
}

func trimDiagErr(s string) string {
	s = strings.TrimSpace(s)
	if len(s) > 140 {
		return s[:140] + "..."
	}
	return s
}
