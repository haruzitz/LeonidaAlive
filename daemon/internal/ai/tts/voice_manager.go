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
	"strings"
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
		piper:        NewPiperClient(),
		edge:         NewEdgeNeuralClient(),
	}
}

func (vm *VoiceManager) CustomDir() string {
	return vm.customDir
}

// EnsureVoiceForNPC deterministically assigns a matching gender/age/PT-BR neural voice to an NPC and persists it.
func (vm *VoiceManager) EnsureVoiceForNPC(npc *memory.NPC) (memory.VoiceProfile, error) {
	if npc.VoiceProfileID != "" {
		if vp, err := vm.store.GetVoice(npc.VoiceProfileID); err == nil {
			return vp, nil
		}
	}
	voices, err := vm.store.ListVoices()
	if err != nil || len(voices) == 0 {
		return memory.VoiceProfile{ID: "edge_antonio", Provider: "edge_tts", ProviderVoiceID: "pt-BR-AntonioNeural"}, nil
	}

	// Prefer voices whose provider is currently ready (has key or requires no key).
	ready := make([]memory.VoiceProfile, 0, len(voices))
	for _, v := range voices {
		if len(vm.pool.CandidatesForProvider(v.Provider, "")) > 0 {
			ready = append(ready, v)
		}
	}
	if len(ready) == 0 {
		ready = voices
	}

	gender := strings.ToLower(npc.Gender)
	filtered := make([]memory.VoiceProfile, 0, len(ready))
	for _, v := range ready {
		if gender == "male" || gender == "female" {
			if strings.EqualFold(v.Gender, gender) || v.Gender == "any" {
				filtered = append(filtered, v)
			}
		}
	}
	if len(filtered) == 0 {
		filtered = ready
	}

	h := sha1.Sum([]byte(npc.SignatureHash + "|" + npc.ID))
	idx := int(h[0]) % len(filtered)
	chosen := filtered[idx]
	npc.VoiceProfileID = chosen.ID
	_ = vm.store.SetNPCVoice(npc.ID, chosen.ID)
	return chosen, nil
}

// SynthesizeForVoice synthesizes text using the NPC's assigned voice, falling back smoothly across providers if needed.
func (vm *VoiceManager) SynthesizeForVoice(ctx context.Context, vp memory.VoiceProfile, text, emotion string) (SynthResult, error) {
	req := SynthRequest{
		Text:        text,
		VoiceID:     vp.ProviderVoiceID,
		StylePrompt: vp.StylePrompt,
		Emotion:     emotion,
		CloneWav:    vp.CloneWavDir,
	}

	// 1. Try primary voice's provider across all its pool keys
	cands := vm.pool.CandidatesForProvider(vp.Provider, "")
	for _, cand := range cands {
		t0 := time.Now()
		pcm, err := vm.invokeProvider(ctx, cand, req)
		if err == nil && len(pcm) > 0 {
			lat := time.Since(t0).Milliseconds()
			vm.pool.ReportSuccess(cand.KeyID, lat)
			return SynthResult{PCM24kMono: pcm, ProviderID: cand.Provider.ID, VoiceID: vp.ProviderVoiceID, LatencyMs: lat}, nil
		}
		reportTTSError(vm.pool, cand.KeyID, err)
	}

	// 2. Try configured tts_fallback role candidates (matching gender on edge_tts if needed)
	fbCands := vm.pool.CandidatesForRole("tts_fallback")
	for _, cand := range fbCands {
		fbReq := req
		if cand.Provider.ID == "edge_tts" {
			if strings.EqualFold(vp.Gender, "female") {
				fbReq.VoiceID = "pt-BR-FranciscaNeural"
			} else {
				fbReq.VoiceID = "pt-BR-AntonioNeural"
			}
		} else {
			fbReq.VoiceID = ""
		}
		t0 := time.Now()
		pcm, err := vm.invokeProvider(ctx, cand, fbReq)
		if err == nil && len(pcm) > 0 {
			lat := time.Since(t0).Milliseconds()
			vm.pool.ReportSuccess(cand.KeyID, lat)
			return SynthResult{PCM24kMono: pcm, ProviderID: cand.Provider.ID, VoiceID: fbReq.VoiceID, LatencyMs: lat}, nil
		}
		reportTTSError(vm.pool, cand.KeyID, err)
	}

	return SynthResult{}, errors.New("todos os provedores TTS falharam")
}

// PreviewVoice generates (or returns cached) WAV audio bytes for listening in the HUD / Dashboard.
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
