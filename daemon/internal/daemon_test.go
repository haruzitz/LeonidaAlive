package internal_test

import (
	"bytes"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/llm"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/stt"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/tts"
	"github.com/haruzitz/leonida-alive/daemon/internal/audio"
	"github.com/haruzitz/leonida-alive/daemon/internal/config"
	"github.com/haruzitz/leonida-alive/daemon/internal/crypto"
	"github.com/haruzitz/leonida-alive/daemon/internal/ipc"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
	"github.com/haruzitz/leonida-alive/daemon/internal/pipeline"
	"github.com/haruzitz/leonida-alive/daemon/internal/web"
	"github.com/haruzitz/leonida-alive/daemon/internal/worldsim"
)

func TestDPAPIRoundTrip(t *testing.T) {
	orig := "sk-test-leonida-alive-1234567890"
	enc, err := crypto.ProtectKey(orig)
	if err != nil {
		t.Fatalf("ProtectKey failed: %v", err)
	}
	if !strings.HasPrefix(enc, "dpapi:") || strings.Contains(enc, orig) {
		t.Fatalf("expected dpapi prefix and opaque ciphertext, got %s", enc)
	}
	dec, err := crypto.UnprotectKey(enc)
	if err != nil || dec != orig {
		t.Fatalf("UnprotectKey mismatch: %v / %s", err, dec)
	}
	if m := crypto.MaskKey(orig); m != "sk-t...7890" {
		t.Fatalf("unexpected mask: %s", m)
	}
}

func TestMemorySQLiteHybridSearchAndZeroSAPI(t *testing.T) {
	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatalf("OpenDB: %v", err)
	}
	defer db.Close()
	store := memory.NewStore(db)

	voices, err := store.ListVoices()
	if err != nil || len(voices) == 0 {
		t.Fatalf("expected seeded voices, got %d (%v)", len(voices), err)
	}
	for _, v := range voices {
		if strings.Contains(strings.ToLower(v.Provider), "sapi") || strings.Contains(strings.ToLower(v.Provider), "windows") {
			t.Fatalf("forbidden Windows SAPI voice found: %+v", v)
		}
	}

	npc, err := store.UpsertNPC(memory.NPC{
		ID:            "npc_carlos_test",
		SignatureHash: "sig_carlos",
		Name:          "Carlos Test",
		Gender:        "male",
		Occupation:    "Taxista",
		LastZone:      "Wynwood",
	})
	if err != nil {
		t.Fatalf("UpsertNPC: %v", err)
	}
	_, _ = store.AddMemory(npc.ID, "player", "player", "O jogador me ajudou a consertar o pneu do táxi em Wynwood.", 9, 0.8, "direct")
	_, _ = store.AddMemory(npc.ID, "event", "ev1", "Choveu muito ontem na praia.", 2, 0.0, "direct")

	found, err := store.SearchRelevantMemories(npc.ID, "táxi pneu Wynwood", 3)
	if err != nil || len(found) == 0 {
		t.Fatalf("SearchRelevantMemories failed: %v", err)
	}
	if !strings.Contains(found[0].Content, "táxi") {
		t.Fatalf("expected taxi memory ranked #1, got: %s", found[0].Content)
	}
}

func TestKeyPoolFailover429And401(t *testing.T) {
	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	p, err := pool.NewPool(db)
	if err != nil {
		t.Fatal(err)
	}
	k1, err := p.AddKey("gemini", "Gem1", "AIzaKeyOne111111")
	if err != nil {
		t.Fatal(err)
	}
	k2, err := p.AddKey("gemini", "Gem2", "AIzaKeyTwo222222")
	if err != nil {
		t.Fatal(err)
	}

	// Simulate 429 on k1 with Retry-After: 60
	hdr := http.Header{}
	hdr.Set("Retry-After", "60")
	p.ReportFailure(k1.ID, 429, hdr, "rate limited")

	// Simulate 401 on k2? No, keep k2 healthy and check it is selected next
	cands := p.CandidatesForProvider("gemini", "")
	if len(cands) != 1 || cands[0].KeyID != k2.ID {
		t.Fatalf("expected only k2 healthy after k1 429 cooldown, got %+v", cands)
	}

	p.ReportFailure(k2.ID, 401, nil, "bad key")
	if len(p.CandidatesForProvider("gemini", "")) != 0 {
		t.Fatalf("expected 0 healthy gemini keys after k2 401")
	}
}

type mockLLM struct {
	calls int
}

func (m *mockLLM) StreamChat(ctx context.Context, baseURL, apiKey string, req llm.StreamRequest) (llm.StreamResult, error) {
	m.calls++
	if m.calls == 1 {
		// Simulate reasoning model returning empty content
		return llm.StreamResult{WasEmpty: true, WasReasoning: true}, &llm.ProviderError{
			StatusCode: 200,
			EmptyBody:  true,
			Message:    "empty reasoning output",
		}
	}
	reply := "[HUMOR:alegre] [ACAO:acenar] E aí parceiro! Tudo tranquilo por Vice Beach hoje."
	if req.OnToken != nil {
		req.OnToken(reply)
	}
	return llm.StreamResult{Text: reply, Model: req.Model, LatencyMs: 42}, nil
}

func TestReasoningGuardFailover(t *testing.T) {
	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	p, _ := pool.NewPool(db)
	_, _ = p.AddKey("groq", "Groq1", "gsk_test_11111111")
	_, _ = p.AddKey("gemini", "Gem1", "AIza_test_2222222")

	mock := &mockLLM{}
	router := llm.NewRouterWithClients(p, mock, mock)
	res, err := router.StreamRole(context.Background(), "fast_router", llm.StreamRequest{
		Messages:    []llm.Message{{Role: "user", Content: "Oi"}},
		Temperature: 0.7,
		MaxTokens:   100,
	}, nil)
	if err != nil {
		t.Fatalf("expected reasoning guard failover to succeed, got: %v", err)
	}
	if mock.calls < 2 || !strings.Contains(res.Text, "Vice Beach") {
		t.Fatalf("unexpected result: calls=%d text=%q", mock.calls, res.Text)
	}
}

func TestSentenceChunkerPTBR(t *testing.T) {
	sc := pipeline.NewSentenceChunker()
	tokens := []string{"[HUMOR:aleg", "re] [ACAO:seg", "uir] ", "Fala Sr.", " Silva! ", "Tudo certo por aqui? ", "Bora lá"}
	var sentences []string
	for _, tok := range tokens {
		sentences = append(sentences, sc.Feed(tok)...)
	}
	if rem := sc.Flush(); rem != "" {
		sentences = append(sentences, rem)
	}
	if sc.Parsed.Mood != "alegre" || sc.Parsed.Action != "seguir" {
		t.Fatalf("tags failed: %+v", sc.Parsed)
	}
	if len(sentences) != 3 {
		t.Fatalf("expected 3 sentences (preserving 'Sr. Silva!'), got %d: %#v", len(sentences), sentences)
	}
}

func TestIPCBinaryFramingAndPCMChunk(t *testing.T) {
	pcm := make([]byte, 960)
	frameBytes, err := ipc.EncodeAudioPCMChunk(7, 42, 1, 24000, ipc.AudioFlagCancelPrevious, ipc.EmotionToID("alegre"), pcm)
	if err != nil {
		t.Fatal(err)
	}
	decoded, err := ipc.DecodeFrame(bytes.NewReader(frameBytes))
	if err != nil {
		t.Fatal(err)
	}
	if decoded.Opcode != ipc.OpAudioPCMChunk || decoded.CorrID != 7 || len(decoded.Payload) != ipc.AudioHeaderSize+len(pcm) {
		t.Fatalf("unexpected decoded frame: %+v", decoded)
	}
}

func TestWorldSimAndWebAPISmoke(t *testing.T) {
	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	store := memory.NewStore(db)
	p, _ := pool.NewPool(db)
	llmR := llm.NewRouterWithClients(p, &mockLLM{}, &mockLLM{})
	sttR := stt.NewRouter(p)
	vm := tts.NewVoiceManager(store, p, t.TempDir())
	mic := audio.NewMicRecorder()
	cfg := config.DefaultConfig()
	locales := config.LoadLocales("")
	orch := pipeline.NewOrchestrator(cfg, locales, store, p, llmR, sttR, vm, mic)
	world := worldsim.NewEngine(store, p, llmR, orch)

	out, err := world.ProcessWorldEvent(context.Background(), memory.WorldEvent{
		EventType: "shootout",
		Zone:      "Ocean Beach",
		Summary:   "Tiroteio perto do hotel art déco.",
		Severity:  4,
	})
	if err != nil {
		t.Fatalf("ProcessWorldEvent: %v", err)
	}
	if out["gossip"] == nil || out["post"] == nil || out["article"] == nil {
		t.Fatalf("expected gossip, social post, and breaking news article: %+v", out)
	}

	srv := web.NewServer(store, p, vm, orch, world, mic, func() bool { return false }, nil)
	ts := httptest.NewServer(srv.Handler())
	defer ts.Close()

	for _, path := range []string{"/", "/api/health", "/api/config", "/api/keys", "/api/voices", "/api/npcs", "/api/world/feed", "/api/world/news", "/api/world/gossip"} {
		resp, err := http.Get(ts.URL + path)
		if err != nil {
			t.Fatalf("GET %s: %v", path, err)
		}
		resp.Body.Close()
		if resp.StatusCode != 200 {
			t.Fatalf("GET %s status=%d", path, resp.StatusCode)
		}
	}

	// Test SMS endpoint + ally action
	smsBody := `{"npc_id":"npc_mateus_silva","body":"Vem comigo agora!"}`
	resp, err := http.Post(ts.URL+"/api/phone/messages", "application/json", strings.NewReader(smsBody))
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != 201 {
		t.Fatalf("SMS status=%d", resp.StatusCode)
	}
	var smsResp map[string]any
	_ = json.NewDecoder(resp.Body).Decode(&smsResp)
	if smsResp["npc_msg"] == nil {
		t.Fatalf("expected npc_msg reply")
	}
	_ = time.Second
}

func TestV110ModelsAutoDiscoveryKeybindsAndP0Preemption(t *testing.T) {
	cfg := config.DefaultConfig()
	if cfg.Keybinds.PTTKey != 0x62 || cfg.Keybinds.HUDToggleKey != 0x63 || cfg.Keybinds.TextChatKey != 0x6F || cfg.Keybinds.CancelKey != 0x6A {
		t.Fatalf("unexpected v1.1.0 keybind defaults: %+v", cfg.Keybinds)
	}
	if !cfg.AmbientVoiceEnabled {
		t.Fatalf("expected AmbientVoiceEnabled=true by default")
	}

	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	p, err := pool.NewPool(db)
	if err != nil {
		t.Fatal(err)
	}

	// Verify 2026 seeded models (no retired llama-3.3-70b-versatile / llama-3.1-8b-instant)
	snap := p.Snapshot()
	rawSnap, _ := json.Marshal(snap)
	snapStr := string(rawSnap)
	if strings.Contains(snapStr, "llama-3.3-70b-versatile") || strings.Contains(snapStr, "llama-3.1-8b-instant") {
		t.Fatalf("retired Groq models still present in snapshot: %s", snapStr)
	}
	if !strings.Contains(snapStr, "gemini-3.1-flash-lite") || !strings.Contains(snapStr, "gemini-3.8-flash-tts") || !strings.Contains(snapStr, "openai/gpt-oss-20b") {
		t.Fatalf("expected 2026 models in snapshot, got: %s", snapStr)
	}

	// Mock /models endpoint for auto-discovery
	var sawXGoogAQ bool
	var sawUnexpectedBearer bool
	mockModelsSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.Header.Get("x-goog-api-key"), "AQ.") {
			sawXGoogAQ = true
		}
		if r.Header.Get("Authorization") != "" {
			sawUnexpectedBearer = true
		}
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"models":[{"name":"models/gemini-3.1-flash-lite"},{"name":"models/gemini-3.8-flash-tts"}]}`))
	}))
	defer mockModelsSrv.Close()

	_ = p.UpdateProvider("gemini", mockModelsSrv.URL, "gemini-3.1-flash-lite", true)
	_, _ = p.AddKey("gemini", "AQ Token", "AQ.test_oauth_token_123456")

	discovered, err := p.DiscoverModels(context.Background(), "gemini")
	if err != nil {
		t.Fatalf("DiscoverModels failed: %v", err)
	}
	if !sawXGoogAQ || sawUnexpectedBearer || len(discovered) != 2 || discovered[0] != "gemini-3.1-flash-lite" {
		t.Fatalf("unexpected discovery: sawXGoogAQ=%v sawUnexpectedBearer=%v models=%v", sawXGoogAQ, sawUnexpectedBearer, discovered)
	}

	// Verify P2 ambient session is immediately cancelled on CancelActive / P0 preemption
	store := memory.NewStore(db)
	llmR := llm.NewRouterWithClients(p, &mockLLM{}, &mockLLM{})
	sttR := stt.NewRouter(p)
	vm := tts.NewVoiceManager(store, p, t.TempDir())
	mic := audio.NewMicRecorder()
	orch := pipeline.NewOrchestrator(cfg, config.LoadLocales(""), store, p, llmR, sttR, vm, mic)

	p2Ctx, _ := orch.BeginAmbientSession(context.Background())
	if p2Ctx.Err() != nil {
		t.Fatalf("expected active P2 context")
	}
	orch.CancelActive()
	if p2Ctx.Err() == nil {
		t.Fatalf("expected P2 ambient context to be cancelled immediately on P0 preemption")
	}
}

type failingHangLLM struct {
	reply string
}

func (f *failingHangLLM) StreamChat(ctx context.Context, baseURL, apiKey string, req llm.StreamRequest) (llm.StreamResult, error) {
	if req.OnToken != nil {
		req.OnToken(f.reply)
	}
	return llm.StreamResult{Text: f.reply, ProviderID: "mock", Model: "mock-1"}, nil
}

func buildTestMP3Frames() []byte {
	// Valid MPEG-1 Layer III 128kbps 44100Hz mono frame header: FF FB 90 C4 (417 bytes/frame)
	var buf bytes.Buffer
	for i := 0; i < 4; i++ {
		frame := make([]byte, 417)
		frame[0] = 0xFF
		frame[1] = 0xFB
		frame[2] = 0x90
		frame[3] = 0xC4
		buf.Write(frame)
	}
	return buf.Bytes()
}

func TestV130AuthVisionTTSTimeoutEdgeAndPayloads(t *testing.T) {
	// 1. ParseWAVToPCM24kMono + DecodeMP3ToPCM24kMono both return valid 24kHz mono PCM > 0 bytes
	rawPCM := make([]byte, 2400)
	wav := tts.WrapPCM24kMonoAsWAV(rawPCM)
	parsedWAV, err := tts.ParseWAVToPCM24kMono(wav)
	if err != nil || len(parsedWAV) != len(rawPCM) {
		t.Fatalf("ParseWAVToPCM24kMono failed: err=%v len=%d", err, len(parsedWAV))
	}
	mp3Bytes := buildTestMP3Frames()
	decodedMP3, err := tts.DecodeMP3ToPCM24kMono(mp3Bytes)
	if err != nil || len(decodedMP3) == 0 {
		t.Fatalf("DecodeMP3ToPCM24kMono failed: err=%v len=%d", err, len(decodedMP3))
	}

	// 2. Gemini x-goog-api-key (no Bearer) + multimodal inlineData
	var sawXGoog, sawBearer, sawInlineImage bool
	gemMock := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.Header.Get("x-goog-api-key"), "AQ.") {
			sawXGoog = true
		}
		if r.Header.Get("Authorization") != "" {
			sawBearer = true
		}
		var reqBody map[string]any
		_ = json.NewDecoder(r.Body).Decode(&reqBody)
		rawJSON, _ := json.Marshal(reqBody)
		if strings.Contains(string(rawJSON), `"inlineData"`) && strings.Contains(string(rawJSON), `"image/jpeg"`) {
			sawInlineImage = true
		}
		w.Header().Set("Content-Type", "text/event-stream")
		_, _ = w.Write([]byte("data: {\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"E aí, curtindo Vice City!\"}]}}]}\n\n"))
	}))
	defer gemMock.Close()

	gc := llm.NewGeminiClient()
	res, err := gc.StreamChat(context.Background(), gemMock.URL, "AQ.vision_key_123", llm.StreamRequest{
		Model: "gemini-3.1-flash-lite",
		Messages: []llm.Message{
			{Role: "system", Content: "Curto PT-BR."},
			{Role: "user", Content: "Como eu tô vestido?", ImageBase64JPEG: "/9j/4AAQSkZJRg=="},
		},
		Temperature: 0.7,
		MaxTokens:   100,
	})
	if err != nil || !sawXGoog || sawBearer || !sawInlineImage || !strings.Contains(res.Text, "Vice City") {
		t.Fatalf("Gemini AQ + vision check failed: err=%v xGoog=%v bearer=%v img=%v text=%q", err, sawXGoog, sawBearer, sawInlineImage, res.Text)
	}

	// 3. Compact Event Bus payloads < 8 KB
	db, err := memory.OpenDB(":memory:")
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	p, err := pool.NewPool(db)
	if err != nil {
		t.Fatal(err)
	}
	store := memory.NewStore(db)
	vm := tts.NewVoiceManager(store, p, t.TempDir())
	llmR := llm.NewRouterWithClients(p, &failingHangLLM{reply: "[HUMOR:alegre] Opa, fala comigo meu chapa!"}, &failingHangLLM{reply: "Opa!"})
	orch := pipeline.NewOrchestrator(config.DefaultConfig(), config.LoadLocales(""), store, p, llmR, stt.NewRouter(p), vm, audio.NewMicRecorder())
	world := worldsim.NewEngine(store, p, llmR, orch)

	worldBytes, _ := json.Marshal(world.BuildCompactSnapshot())
	keyBytes, _ := json.Marshal(p.CompactSnapshot())
	if len(worldBytes) >= 8192 || len(keyBytes) >= 8192 {
		t.Fatalf("Event Bus payload exceeds 8KB: world=%d keys=%d", len(worldBytes), len(keyBytes))
	}

	// 4. Primary TTS hangs > primaryTimeout -> fails over automatically to Edge Neural mock WebSocket (MP3 -> PCM)
	hangingTTS := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		select {
		case <-time.After(2 * time.Second):
		case <-r.Context().Done():
		}
	}))
	defer hangingTTS.Close()

	upgrader := websocket.Upgrader{CheckOrigin: func(r *http.Request) bool { return true }}
	edgeMock := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		c, err := upgrader.Upgrade(w, r, nil)
		if err != nil {
			return
		}
		defer c.Close()
		_, _, _ = c.ReadMessage() // speech.config
		_, _, _ = c.ReadMessage() // ssml
		hdr := []byte("Path:audio\r\n")
		pkt := make([]byte, 2+len(hdr)+len(mp3Bytes))
		pkt[0] = byte(len(hdr) >> 8)
		pkt[1] = byte(len(hdr) & 0xFF)
		copy(pkt[2:], hdr)
		copy(pkt[2+len(hdr):], mp3Bytes)
		_ = c.WriteMessage(websocket.BinaryMessage, pkt)
		_ = c.WriteMessage(websocket.TextMessage, []byte("X-RequestId:1\r\nPath:turn.end\r\n\r\n"))
	}))
	defer edgeMock.Close()

	_ = p.UpdateProvider("gemini", hangingTTS.URL, "gemini-3.1-flash-lite", true)
	_, _ = p.AddKey("gemini", "HangKey", "AIzaHangTestKey12345")
	vm.SetTimeoutsForTest(120*time.Millisecond, 2*time.Second)
	vm.SetEdgeBaseURLForTest("ws" + strings.TrimPrefix(edgeMock.URL, "http"))

	sRes, err := vm.SynthesizeForVoice(context.Background(), memory.VoiceProfile{
		ID: "gemini_puck", Provider: "gemini", ProviderVoiceID: "Puck", Gender: "male",
	}, "Fala comigo!", "alegre")
	if err != nil || sRes.ProviderID != "edge_tts" || len(sRes.PCM24kMono) == 0 {
		t.Fatalf("expected Edge TTS failover PCM > 0, got err=%v prov=%s len=%d", err, sRes.ProviderID, len(sRes.PCM24kMono))
	}

	// 5. Total TTS failure never hangs in 'thinking': preserves Subtitle + ToastText & resets Phase to 'idle' <= 1s
	edgeFail := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "blocked", http.StatusForbidden)
	}))
	defer edgeFail.Close()
	vm.SetEdgeBaseURLForTest("ws" + strings.TrimPrefix(edgeFail.URL, "http"))
	orch.SetTimeoutsForTest(2*time.Second, 80*time.Millisecond)
	orch.UpdateWorld(pipeline.WorldSnapshot{
		PlayerZone: "Ocean Beach",
		TargetNPC:  &pipeline.WorldNPCInfo{Handle: 77, Signature: "ped_m_v130", Name: "Bruno Mendes", Gender: "male"},
	})
	orch.HandleTextChat("Tudo certo por aqui?", "ped_m_v130")
	time.Sleep(250 * time.Millisecond)

	hud := orch.CurrentHUD()
	if hud.Phase != "idle" || hud.Subtitle == "" || hud.ToastText == "" {
		t.Fatalf("expected HUD reset to idle <= 1s with subtitle+toast, got %+v", hud)
	}
}
