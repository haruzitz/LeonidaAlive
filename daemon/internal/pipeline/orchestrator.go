package pipeline

import (
	"context"
	"encoding/json"
	"fmt"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/llm"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/stt"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/tts"
	"github.com/haruzitz/leonida-alive/daemon/internal/audio"
	"github.com/haruzitz/leonida-alive/daemon/internal/config"
	"github.com/haruzitz/leonida-alive/daemon/internal/ipc"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
)

type WorldNPCInfo struct {
	Handle     uint32  `json:"handle"`
	Signature  string  `json:"signature"`
	Name       string  `json:"name"`
	Gender     string  `json:"gender"`
	AgeBracket string  `json:"age_bracket"`
	Occupation string  `json:"occupation,omitempty"`
	Distance   float64 `json:"distance"`
	X          float64 `json:"x"`
	Y          float64 `json:"y"`
	Z          float64 `json:"z"`
	InVehicle  bool    `json:"in_vehicle"`
	IsAimed    bool    `json:"is_aimed"`
}

type WorldSnapshot struct {
	PlayerZone  string         `json:"zone"`
	Weather     string         `json:"weather"`
	GameTime    string         `json:"game_time"`
	WantedLevel int            `json:"wanted_level"`
	PlayerX     float64        `json:"player_x"`
	PlayerY     float64        `json:"player_y"`
	PlayerZ     float64        `json:"player_z"`
	TargetNPC   *WorldNPCInfo  `json:"target_npc,omitempty"`
	NearbyNPCs  []WorldNPCInfo `json:"nearby_npcs"`
}

type HUDState struct {
	Phase        string  `json:"phase"` // idle | recording | transcribing | thinking | speaking | error
	VULevel      float64 `json:"vu_level"`
	DurationSec  float64 `json:"duration_sec"`
	TargetName   string  `json:"target_name"`
	TargetGender string  `json:"target_gender,omitempty"`
	TargetID     string  `json:"target_id"`
	Transcript   string  `json:"transcript"`
	Subtitle     string  `json:"subtitle"`
	Mood         string  `json:"mood"`
	Provider     string  `json:"provider"`
	LatencyMs    int64   `json:"latency_ms"`
	ErrorText    string  `json:"error_text"`
	UpdatedAt    int64   `json:"updated_at"`
}

type Orchestrator struct {
	cfgMu     sync.RWMutex
	cfg       config.RuntimeConfig
	locales   *config.LocaleBundle
	store     *memory.Store
	pool      *pool.Pool
	llmRouter *llm.Router
	sttRouter *stt.Router
	voiceMgr  *tts.VoiceManager
	mic       *audio.MicRecorder

	emitHUD    func(HUDState)
	emitAction func(npcHandle uint32, npcID, action, mood string)
	emitAudio  func(speechID, npcHandle, seq uint32, flags, emotionID uint16, pcm []byte)
	emitEvent  func(topic string, payload any)

	worldMu       sync.RWMutex
	latestWorld   WorldSnapshot
	prewarmedNPC  *memory.NPC
	prewarmedRel  string
	prewarmHandle uint32

	turnMu        sync.Mutex
	activeCancel  context.CancelFunc
	ambientCancel context.CancelFunc
	p0Busy        atomic.Bool
	speechSeq     atomic.Uint32
	hudState      HUDState
}

func NewOrchestrator(
	cfg config.RuntimeConfig,
	locales *config.LocaleBundle,
	store *memory.Store,
	p *pool.Pool,
	llmR *llm.Router,
	sttR *stt.Router,
	vm *tts.VoiceManager,
	mic *audio.MicRecorder,
) *Orchestrator {
	return &Orchestrator{
		cfg:       cfg,
		locales:   locales,
		store:     store,
		pool:      p,
		llmRouter: llmR,
		sttRouter: sttR,
		voiceMgr:  vm,
		mic:       mic,
		hudState: HUDState{
			Phase:     "idle",
			UpdatedAt: time.Now().UnixMilli(),
		},
	}
}

func (o *Orchestrator) SetCallbacks(
	emitHUD func(HUDState),
	emitAction func(npcHandle uint32, npcID, action, mood string),
	emitAudio func(speechID, npcHandle, seq uint32, flags, emotionID uint16, pcm []byte),
	emitEvent func(topic string, payload any),
) {
	o.emitHUD = emitHUD
	o.emitAction = emitAction
	o.emitAudio = emitAudio
	o.emitEvent = emitEvent
}

func (o *Orchestrator) UpdateConfig(cfg config.RuntimeConfig) {
	o.cfgMu.Lock()
	o.cfg = cfg
	o.cfgMu.Unlock()
	o.pool.SetAmbientDensity(cfg.CityLifeDensity)
}

func (o *Orchestrator) Config() config.RuntimeConfig {
	o.cfgMu.RLock()
	defer o.cfgMu.RUnlock()
	return o.cfg
}

func (o *Orchestrator) UpdateWorld(snap WorldSnapshot) {
	o.worldMu.Lock()
	o.latestWorld = snap
	o.worldMu.Unlock()
}

func (o *Orchestrator) LatestWorld() WorldSnapshot {
	o.worldMu.RLock()
	defer o.worldMu.RUnlock()
	return o.latestWorld
}

func (o *Orchestrator) CurrentHUD() HUDState {
	o.turnMu.Lock()
	defer o.turnMu.Unlock()
	return o.hudState
}

func (o *Orchestrator) pushHUD(st HUDState) {
	st.UpdatedAt = time.Now().UnixMilli()
	o.turnMu.Lock()
	o.hudState = st
	o.turnMu.Unlock()
	if o.emitHUD != nil {
		o.emitHUD(st)
	}
}

// HandlePTTStart starts mic recording immediately, emits real-time VU meter at ~30Hz,
// and pre-warms target NPC persona + voice assignment while the player is speaking.
func (o *Orchestrator) HandlePTTStart(targetOverride *WorldNPCInfo) {
	o.p0Busy.Store(true)
	o.CancelActive()
	o.p0Busy.Store(true)
	cfg := o.Config()

	snap := o.LatestWorld()
	target := targetOverride
	if target == nil {
		target = pickBestTarget(snap)
	}

	targetName := o.locales.Get(cfg.Language, "hud.target_none", "Cidadão de Leonida")
	targetGender := "male"
	targetID := ""
	if target != nil {
		if target.Name != "" {
			targetName = target.Name
		} else {
			targetName = "Cidadão Próximo"
		}
		if target.Gender != "" {
			targetGender = target.Gender
		}
		targetID = target.Signature
	}

	// Pre-warm NPC in background during speech recording so STT->LLM adds 0ms DB overhead!
	go o.prewarmTarget(target, snap.PlayerZone)

	o.pushHUD(HUDState{
		Phase:        "recording",
		TargetName:   targetName,
		TargetGender: targetGender,
		TargetID:     targetID,
	})

	lastEmit := time.Now()
	err := o.mic.Start(cfg.MicDeviceID, func(rms, dur float64) {
		if time.Since(lastEmit) < 33*time.Millisecond {
			return
		}
		lastEmit = time.Now()
		o.pushHUD(HUDState{
			Phase:        "recording",
			VULevel:      rms,
			DurationSec:  dur,
			TargetName:   targetName,
			TargetGender: targetGender,
			TargetID:     targetID,
		})
	})
	if err != nil {
		o.p0Busy.Store(false)
		o.pushHUD(HUDState{
			Phase:      "error",
			TargetName: targetName,
			ErrorText:  o.locales.Get(cfg.Language, "errors.no_mic", "Erro no microfone") + ": " + err.Error(),
		})
	}
}

// HandlePTTStop stops mic recording, transcribes audio immediately, and runs the streaming dialogue turn.
func (o *Orchestrator) HandlePTTStop() {
	cfg := o.Config()
	if !o.mic.IsRecording() {
		o.p0Busy.Store(false)
		return
	}
	wavBytes, dur, err := o.mic.Stop()
	if err != nil || dur < 0.15 {
		o.p0Busy.Store(false)
		o.pushHUD(HUDState{Phase: "idle"})
		return
	}

	o.turnMu.Lock()
	ctx, cancel := context.WithTimeout(context.Background(), 45*time.Second)
	o.activeCancel = cancel
	o.turnMu.Unlock()

	targetName := o.hudState.TargetName
	targetID := o.hudState.TargetID
	o.pushHUD(HUDState{
		Phase:       "transcribing",
		DurationSec: dur,
		TargetName:  targetName,
		TargetID:    targetID,
	})

	sttRes, err := o.sttRouter.Transcribe(ctx, wavBytes, cfg.Language)
	if err != nil {
		o.p0Busy.Store(false)
		o.pushHUD(HUDState{
			Phase:      "error",
			TargetName: targetName,
			ErrorText:  "STT: " + err.Error(),
		})
		time.AfterFunc(3*time.Second, func() {
			if o.CurrentHUD().Phase == "error" {
				o.pushHUD(HUDState{Phase: "idle"})
			}
		})
		return
	}

	if o.emitEvent != nil {
		o.emitEvent("stt_result", map[string]any{"text": sttRes.Text, "latency_ms": sttRes.LatencyMs, "provider": sttRes.ProviderID})
	}

	o.runDialogueTurn(ctx, sttRes.Text, nil, targetID)
}

// HandleTextChat runs the exact same low-latency streaming dialogue & voice pipeline from typed text.
func (o *Orchestrator) HandleTextChat(text string, targetNPCID string) {
	text = strings.TrimSpace(text)
	if text == "" {
		return
	}
	o.CancelActive()
	o.p0Busy.Store(true)
	o.turnMu.Lock()
	ctx, cancel := context.WithTimeout(context.Background(), 45*time.Second)
	o.activeCancel = cancel
	o.turnMu.Unlock()

	snap := o.LatestWorld()
	target := pickBestTarget(snap)
	o.prewarmTarget(target, snap.PlayerZone)
	o.runDialogueTurn(ctx, text, target, targetNPCID)
}

func (o *Orchestrator) CancelActive() {
	o.p0Busy.Store(false)
	o.turnMu.Lock()
	if o.activeCancel != nil {
		o.activeCancel()
		o.activeCancel = nil
	}
	if o.ambientCancel != nil {
		o.ambientCancel()
		o.ambientCancel = nil
	}
	o.turnMu.Unlock()
	if o.mic.IsRecording() {
		_, _, _ = o.mic.Stop()
	}
	o.pushHUD(HUDState{Phase: "idle"})
}

// IsBusyForAmbient returns true whenever P0 player interaction (PTT, transcribing, thinking, speaking) is active.
func (o *Orchestrator) IsBusyForAmbient() bool {
	if o.p0Busy.Load() || o.mic.IsRecording() {
		return true
	}
	ph := o.CurrentHUD().Phase
	return ph != "idle" && ph != "ambient"
}

// BeginAmbientSession creates a P2 cancellable context that is preempted in 0ms if the player presses PTT.
func (o *Orchestrator) BeginAmbientSession(parent context.Context) (context.Context, context.CancelFunc) {
	ctx, cancel := context.WithTimeout(parent, 28*time.Second)
	o.turnMu.Lock()
	if o.ambientCancel != nil {
		o.ambientCancel()
	}
	o.ambientCancel = cancel
	o.turnMu.Unlock()
	return ctx, cancel
}

// EnsureWorldNPC materializes a nearby scanned pedestrian into SQLite with a persistent gender-matched voice profile.
func (o *Orchestrator) EnsureWorldNPC(info WorldNPCInfo, zone string) memory.NPC {
	sig := info.Signature
	if sig == "" {
		sig = fmt.Sprintf("ped_%d", info.Handle)
	}
	if existing, err := o.store.GetNPC(sig); err == nil {
		o.healNPCGenderAndRole(&existing, info)
		_, _ = o.voiceMgr.EnsureVoiceForNPC(&existing)
		return existing
	}
	gender := info.Gender
	if gender == "" {
		gender = "male"
	}
	name := info.Name
	if name == "" {
		name = generateLocalName(sig, gender)
	}
	age := info.AgeBracket
	if age == "" {
		age = "adult"
	}
	occ := info.Occupation
	if occ == "" {
		occ = pickOccupation(sig)
	}
	npc, _ := o.store.UpsertNPC(memory.NPC{
		ID:             "npc_" + sanitizeID(sig),
		SignatureHash:  sig,
		Name:           name,
		Gender:         gender,
		AgeBracket:     age,
		AccentRegion:   "Leonida PT-BR",
		Occupation:     occ,
		Bio:            "Morador de Leonida visto em " + zone,
		CurrentMood:    "neutro",
		LastZone:       zone,
		LastCoordsJSON: fmt.Sprintf(`{"x":%.2f,"y":%.2f,"z":%.2f}`, info.X, info.Y, info.Z),
	})
	if npc.ID != "" {
		_, _ = o.voiceMgr.EnsureVoiceForNPC(&npc)
	}
	return npc
}

func (o *Orchestrator) healNPCGenderAndRole(existing *memory.NPC, info WorldNPCInfo) {
	changed := false
	g := strings.ToLower(strings.TrimSpace(info.Gender))
	if (g == "male" || g == "female") && !strings.EqualFold(existing.Gender, g) {
		existing.Gender = g
		existing.VoiceProfileID = ""
		if info.Name != "" {
			existing.Name = info.Name
		} else {
			existing.Name = generateLocalName(existing.SignatureHash, g)
		}
		changed = true
	}
	if info.Occupation != "" && (existing.Occupation == "" || existing.Occupation == "Morador") {
		existing.Occupation = info.Occupation
		changed = true
	}
	if changed {
		if updated, err := o.store.UpsertNPC(*existing); err == nil && updated.ID != "" {
			*existing = updated
		}
	}
}

// SpeakAmbientLine synthesizes and streams one P2 NPC-to-NPC line in 3D from speakerHandle, waiting for real playback duration.
func (o *Orchestrator) SpeakAmbientLine(ctx context.Context, speakerHandle uint32, speaker memory.NPC, listenerName, line string, cancelPrev bool) error {
	line = strings.TrimSpace(line)
	if line == "" || o.p0Busy.Load() || ctx.Err() != nil {
		return context.Canceled
	}
	vp, err := o.voiceMgr.EnsureVoiceForNPC(&speaker)
	if err != nil {
		return err
	}
	res, err := o.voiceMgr.SynthesizeForVoice(ctx, vp, line, speaker.CurrentMood)
	if err != nil {
		return err
	}
	if o.p0Busy.Load() || ctx.Err() != nil {
		return context.Canceled
	}

	o.pushHUD(HUDState{
		Phase:      "ambient",
		TargetName: fmt.Sprintf("%s -> %s", speaker.Name, listenerName),
		TargetID:   speaker.ID,
		Subtitle:   line,
		Mood:       speaker.CurrentMood,
		Provider:   res.ProviderID,
		LatencyMs:  res.LatencyMs,
	})

	speechID := o.speechSeq.Add(1)
	var seq uint32
	flags := uint16(0)
	if cancelPrev {
		flags |= ipc.AudioFlagCancelPrevious
	}
	emotionID := ipc.EmotionToID(speaker.CurrentMood)
	const chunkBytes = 4800
	for off := 0; off < len(res.PCM24kMono); off += chunkBytes {
		if o.p0Busy.Load() || ctx.Err() != nil {
			return context.Canceled
		}
		end := off + chunkBytes
		if end > len(res.PCM24kMono) {
			end = len(res.PCM24kMono)
		}
		if o.emitAudio != nil {
			o.emitAudio(speechID, speakerHandle, seq, flags, emotionID, res.PCM24kMono[off:end])
		}
		flags = 0
		seq++
	}
	if o.emitAudio != nil && seq > 0 {
		o.emitAudio(speechID, speakerHandle, seq, ipc.AudioFlagEOF, emotionID, nil)
	}

	// Wait for exact 24kHz 16-bit mono PCM playback duration (+220ms conversational breath)
	playMs := int64(len(res.PCM24kMono)) * 1000 / (24000 * 2)
	if playMs < 400 {
		playMs = 400
	}
	timer := time.NewTimer(time.Duration(playMs+220) * time.Millisecond)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-timer.C:
		return nil
	}
}

func (o *Orchestrator) FinishAmbientHUD() {
	if o.CurrentHUD().Phase == "ambient" && !o.p0Busy.Load() {
		o.pushHUD(HUDState{Phase: "idle"})
	}
}

func (o *Orchestrator) prewarmTarget(target *WorldNPCInfo, zone string) {
	var npc memory.NPC
	var handle uint32
	if target != nil {
		handle = target.Handle
		npc = o.EnsureWorldNPC(*target, zone)
	} else {
		// Fallback to first pinned NPC for testing outside game / when alone
		list, _ := o.store.ListNPCs(1)
		if len(list) > 0 {
			npc = list[0]
			_, _ = o.voiceMgr.EnsureVoiceForNPC(&npc)
		}
	}

	o.worldMu.Lock()
	o.prewarmedNPC = &npc
	o.prewarmHandle = handle
	o.worldMu.Unlock()
}

func (o *Orchestrator) runDialogueTurn(ctx context.Context, playerText string, explicitTarget *WorldNPCInfo, targetIDOverride string) {
	tTurn0 := time.Now()
	cfg := o.Config()
	snap := o.LatestWorld()

	var npc memory.NPC
	var npcHandle uint32

	if targetIDOverride != "" {
		if found, err := o.store.GetNPC(targetIDOverride); err == nil {
			npc = found
		}
	}
	if npc.ID == "" {
		o.worldMu.RLock()
		if o.prewarmedNPC != nil && o.prewarmedNPC.ID != "" {
			npc = *o.prewarmedNPC
			npcHandle = o.prewarmHandle
		}
		o.worldMu.RUnlock()
	}
	if npc.ID == "" {
		o.prewarmTarget(explicitTarget, snap.PlayerZone)
		o.worldMu.RLock()
		if o.prewarmedNPC != nil {
			npc = *o.prewarmedNPC
			npcHandle = o.prewarmHandle
		}
		o.worldMu.RUnlock()
	}
	if npc.ID == "" {
		o.pushHUD(HUDState{Phase: "error", ErrorText: "Nenhum NPC disponível"})
		return
	}

	voiceProfile, _ := o.voiceMgr.EnsureVoiceForNPC(&npc)
	o.pushHUD(HUDState{
		Phase:        "thinking",
		TargetName:   npc.Name,
		TargetGender: npc.Gender,
		TargetID:     npc.ID,
		Transcript:   playerText,
	})

	// Build compact layered prompt (~1200-2200 tokens, never bloated 12k tokens)
	mems, _ := o.store.SearchRelevantMemories(npc.ID, playerText, 5)
	turns, _ := o.store.RecentTurns(npc.ID, 6)
	msgs := o.buildCompactPrompt(cfg, npc, snap, mems, turns, playerText)

	// Streaming LLM -> Sentence Chunker -> Parallel sequential TTS worker
	chunker := NewSentenceChunker()
	sentenceCh := make(chan string, 16)
	speechID := o.speechSeq.Add(1)

	var ttsWg sync.WaitGroup
	ttsWg.Add(1)
	var firstAudioOnce sync.Once
	var totalSpoken strings.Builder
	var activeProvider string
	var spokenChunks atomic.Int32
	var ttsErrMu sync.Mutex
	var lastTTSErr string

	go func() {
		defer ttsWg.Done()
		var seq uint32
		for sentence := range sentenceCh {
			if ctx.Err() != nil {
				return
			}
			mood := chunker.Parsed.Mood
			if mood == "" {
				mood = npc.CurrentMood
			}
			ttsRes, err := o.voiceMgr.SynthesizeForVoice(ctx, voiceProfile, sentence, mood)
			if err != nil {
				ttsErrMu.Lock()
				lastTTSErr = err.Error()
				ttsErrMu.Unlock()
				continue
			}
			spokenChunks.Add(1)
			if totalSpoken.Len() > 0 {
				totalSpoken.WriteByte(' ')
			}
			totalSpoken.WriteString(sentence)

			firstAudioOnce.Do(func() {
				o.pushHUD(HUDState{
					Phase:        "speaking",
					TargetName:   npc.Name,
					TargetGender: npc.Gender,
					TargetID:     npc.ID,
					Transcript:   playerText,
					Subtitle:     sentence,
					Mood:         mood,
					Provider:     activeProvider + " + " + ttsRes.ProviderID,
					LatencyMs:    time.Since(tTurn0).Milliseconds(),
				})
			})

			// Stream PCM in 4800-byte chunks (~100ms @ 24kHz mono 16-bit) for instant playback + lip-sync
			flags := uint16(0)
			if seq == 0 {
				flags |= ipc.AudioFlagCancelPrevious
			}
			emotionID := ipc.EmotionToID(mood)
			const chunkBytes = 4800
			for off := 0; off < len(ttsRes.PCM24kMono); off += chunkBytes {
				end := off + chunkBytes
				if end > len(ttsRes.PCM24kMono) {
					end = len(ttsRes.PCM24kMono)
				}
				if o.emitAudio != nil {
					o.emitAudio(speechID, npcHandle, seq, flags, emotionID, ttsRes.PCM24kMono[off:end])
				}
				flags = 0
				seq++
			}
			o.pushHUD(HUDState{
				Phase:        "speaking",
				TargetName:   npc.Name,
				TargetGender: npc.Gender,
				TargetID:     npc.ID,
				Transcript:   playerText,
				Subtitle:     sentence,
				Mood:         mood,
				Provider:     activeProvider + " + " + ttsRes.ProviderID,
				LatencyMs:    time.Since(tTurn0).Milliseconds(),
			})
		}
		// Signal EOF
		if o.emitAudio != nil && seq > 0 {
			o.emitAudio(speechID, npcHandle, seq, ipc.AudioFlagEOF, ipc.EmotionToID(chunker.Parsed.Mood), nil)
		}
	}()

	res, err := o.llmRouter.StreamRole(ctx, "main_dialogue", llm.StreamRequest{
		Messages:    msgs,
		Temperature: 0.8,
		MaxTokens:   220,
		OnToken: func(delta string) {
			sentences := chunker.Feed(delta)
			for _, s := range sentences {
				select {
				case sentenceCh <- s:
				case <-ctx.Done():
					return
				}
			}
		},
	}, compactMessages)

	var fallbackLine string
	if err == nil {
		activeProvider = res.ProviderID + "/" + res.Model
		if rem := chunker.Flush(); rem != "" {
			sentenceCh <- rem
		}
		close(sentenceCh)
		ttsWg.Wait()
	} else {
		// Visible error + emergency fallback line so the NPC NEVER goes silently mute!
		fallbackLine = emergencyFallbackLine(npc, playerText, cfg.Language)
		activeProvider = "fallback-local"
		o.pushHUD(HUDState{
			Phase:        "error",
			TargetName:   npc.Name,
			TargetGender: npc.Gender,
			TargetID:     npc.ID,
			Transcript:   playerText,
			Subtitle:     fallbackLine,
			ErrorText:    err.Error(),
			LatencyMs:    time.Since(tTurn0).Milliseconds(),
		})
		sentenceCh <- fallbackLine
		close(sentenceCh)
		ttsWg.Wait()
	}

	cleanReply, tags := ExtractTags(res.Text)
	if cleanReply == "" {
		cleanReply = totalSpoken.String()
	}
	if cleanReply == "" {
		cleanReply = fallbackLine
	}
	mood := tags.Mood
	if mood == "" {
		mood = npc.CurrentMood
	}

	// Never hang stuck in "thinking" if TTS failed on every sentence: still show the subtitle + clear TTS error!
	graceWait := 2600 * time.Millisecond
	if spokenChunks.Load() == 0 && ctx.Err() == nil {
		ttsErrMu.Lock()
		tErr := lastTTSErr
		ttsErrMu.Unlock()
		if tErr == "" && err != nil {
			tErr = err.Error()
		}
		if tErr == "" {
			tErr = "nenhum provedor TTS respondeu"
		}
		o.pushHUD(HUDState{
			Phase:        "error",
			TargetName:   npc.Name,
			TargetGender: npc.Gender,
			TargetID:     npc.ID,
			Transcript:   playerText,
			Subtitle:     cleanReply,
			Mood:         mood,
			Provider:     activeProvider,
			ErrorText:    "TTS: " + tErr,
			LatencyMs:    time.Since(tTurn0).Milliseconds(),
		})
		graceWait = 4500 * time.Millisecond
	}

	if o.emitAction != nil && tags.Action != "" && tags.Action != "nenhuma" {
		o.emitAction(npcHandle, npc.ID, tags.Action, mood)
	}

	// Persist conversation + memory + relationship asynchronously (0ms impact on audio)
	o.p0Busy.Store(false)
	go o.postTurnMemory(npc, playerText, cleanReply, mood, tags.Action, tags.Thought, snap.PlayerZone, time.Since(tTurn0).Milliseconds(), activeProvider)

	// Return HUD to idle after subtitle grace window (timestamp-guarded so we never clobber a newer turn)
	turnStamp := o.CurrentHUD().UpdatedAt
	go func(expectedStamp int64, wait time.Duration) {
		time.Sleep(wait)
		if o.p0Busy.Load() {
			return
		}
		cur := o.CurrentHUD()
		if cur.UpdatedAt == expectedStamp && (cur.Phase == "thinking" || cur.Phase == "speaking" || cur.Phase == "error") {
			o.pushHUD(HUDState{Phase: "idle"})
		}
	}(turnStamp, graceWait)
}

func (o *Orchestrator) buildCompactPrompt(cfg config.RuntimeConfig, npc memory.NPC, snap WorldSnapshot, mems []memory.MemoryItem, turns []memory.Turn, playerText string) []llm.Message {
	baseSys := o.locales.Get(cfg.Language, "prompts.system_base_ptbr", "Responda em PT-BR natural como morador de Leonida em 1-3 frases curtas.")
	var sb strings.Builder
	sb.WriteString(baseSys)
	sb.WriteString(fmt.Sprintf("\nIdentidade: %s | Profissão: %s | Bio: %s | Humor: %s | Relação com jogador: %s (Amizade %.0f, Confiança %.0f, Medo %.0f, Romance %.0f).",
		npc.Name, npc.Occupation, npc.Bio, npc.CurrentMood, npc.StatusLabel, npc.Friendship, npc.Trust, npc.Fear, npc.Romance))
	if snap.PlayerZone != "" {
		sb.WriteString(fmt.Sprintf("\nAmbiente agora: Bairro=%s, Hora=%s, Clima=%s, Procurado=%d.", snap.PlayerZone, snap.GameTime, snap.Weather, snap.WantedLevel))
	}
	if len(mems) > 0 {
		sb.WriteString("\nMemórias relevantes:")
		for _, m := range mems {
			sb.WriteString("\n- " + m.Content)
		}
	}

	msgs := []llm.Message{{Role: "system", Content: sb.String()}}
	for _, t := range turns {
		role := "user"
		if t.Speaker != "player" {
			role = "assistant"
		}
		msgs = append(msgs, llm.Message{Role: role, Content: t.Text})
	}
	msgs = append(msgs, llm.Message{Role: "user", Content: playerText})
	return msgs
}

func (o *Orchestrator) postTurnMemory(npc memory.NPC, playerText, reply, mood, action, thought, zone string, latencyMs int64, provider string) {
	_ = o.store.AppendTurn(npc.ID, "player", playerText, "neutro", "nenhuma", 0, "")
	_ = o.store.AppendTurn(npc.ID, npc.ID, reply, mood, action, latencyMs, provider)

	if thought == "" {
		thought = fmt.Sprintf("Acabei de falar com aquela pessoa sobre '%s'.", trimWords(playerText, 8))
	}
	_ = o.store.UpdateNPCState(npc.ID, mood, thought, zone)

	dFriend, dTrust, dFear, dRom := 1.0, 0.5, 0.0, 0.0
	if mood == "irritado" || mood == "desconfiado" {
		dFriend = -2.0
		dTrust = -1.5
	} else if mood == "assustado" {
		dFear = 4.0
		dFriend = -1.5
	} else if mood == "apaixonado" {
		dRom = 3.5
		dFriend = 2.0
	} else if mood == "alegre" {
		dFriend = 2.5
		dTrust = 1.5
	}
	_ = o.store.AdjustRelationship(npc.ID, dFriend, dTrust, dFear, dRom, 3.0)

	memContent := fmt.Sprintf("Conversou em %s: jogador disse '%s' e eu respondi '%s'.", zone, trimWords(playerText, 12), trimWords(reply, 14))
	_, _ = o.store.AddMemory(npc.ID, "player", "player", memContent, 5, 0.2, "direct")

	if o.emitEvent != nil {
		if updated, err := o.store.GetNPC(npc.ID); err == nil {
			o.emitEvent("npc_updated", updated)
		}
	}
}

func compactMessages(msgs []llm.Message) []llm.Message {
	if len(msgs) <= 2 {
		return msgs
	}
	// Keep system + last user message for 413 TPM recovery
	return []llm.Message{msgs[0], msgs[len(msgs)-1]}
}

func pickBestTarget(snap WorldSnapshot) *WorldNPCInfo {
	if snap.TargetNPC != nil {
		return snap.TargetNPC
	}
	var best *WorldNPCInfo
	for i := range snap.NearbyNPCs {
		c := &snap.NearbyNPCs[i]
		if c.IsAimed {
			return c
		}
		if best == nil || c.Distance < best.Distance {
			best = c
		}
	}
	return best
}

func emergencyFallbackLine(npc memory.NPC, playerText, lang string) string {
	if lang == "en-US" {
		return fmt.Sprintf("Hold on, signal's crazy around %s right now — catch me in a sec.", npc.LastZone)
	}
	return fmt.Sprintf("Calma aí, tô com a cabeça cheia agora aqui por %s, fala comigo já já.", npc.LastZone)
}

func generateLocalName(sig, gender string) string {
	maleNames := []string{"Rafael Costa", "Lucas Mendes", "Thiago Nogueira", "Bruno Teixeira", "Gabriel Souza", "Diego Santana"}
	femaleNames := []string{"Juliana Alves", "Marina Duarte", "Larissa Prado", "Fernanda Lima", "Bianca Ribeiro", "Carla Monteiro"}
	h := 0
	for _, c := range sig {
		h = (h*31 + int(c)) & 0x7FFFFFFF
	}
	if strings.EqualFold(gender, "female") {
		return femaleNames[h%len(femaleNames)]
	}
	return maleNames[h%len(maleNames)]
}

func pickOccupation(sig string) string {
	jobs := []string{"Barista em Vice Beach", "Motorista de App", "Segurança de Boate", "Entregador", "Vendedor de Rua", "DJ Independente", "Mecânico"}
	h := 0
	for _, c := range sig {
		h = (h*17 + int(c)) & 0x7FFFFFFF
	}
	return jobs[h%len(jobs)]
}

func sanitizeID(s string) string {
	var sb strings.Builder
	for _, r := range strings.ToLower(s) {
		if (r >= 'a' && r <= 'z') || (r >= '0' && r <= '9') || r == '_' {
			sb.WriteRune(r)
		}
	}
	if sb.Len() == 0 {
		return fmt.Sprintf("%d", time.Now().UnixNano())
	}
	return sb.String()
}

func trimWords(s string, maxWords int) string {
	w := strings.Fields(s)
	if len(w) <= maxWords {
		return s
	}
	return strings.Join(w[:maxWords], " ") + "..."
}

func init() {
	_ = json.Marshal
}
