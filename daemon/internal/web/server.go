package web

import (
	"context"
	"embed"
	"encoding/json"
	"io/fs"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/gorilla/websocket"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/tts"
	"github.com/haruzitz/leonida-alive/daemon/internal/audio"
	"github.com/haruzitz/leonida-alive/daemon/internal/config"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
	"github.com/haruzitz/leonida-alive/daemon/internal/pipeline"
	"github.com/haruzitz/leonida-alive/daemon/internal/worldsim"
)

//go:embed static/*
var staticFS embed.FS

type Server struct {
	store    *memory.Store
	pool     *pool.Pool
	voiceMgr *tts.VoiceManager
	orch     *pipeline.Orchestrator
	world    *worldsim.Engine
	mic      *audio.MicRecorder

	ipcConnected func() bool
	onConfigSave func(config.RuntimeConfig)
	onShutdown   func()

	wsMu     sync.Mutex
	wsConns  map[*websocket.Conn]bool
	upgrader websocket.Upgrader
}

func NewServer(
	store *memory.Store,
	p *pool.Pool,
	vm *tts.VoiceManager,
	orch *pipeline.Orchestrator,
	world *worldsim.Engine,
	mic *audio.MicRecorder,
	ipcConnected func() bool,
	onConfigSave func(config.RuntimeConfig),
) *Server {
	return &Server{
		store:        store,
		pool:         p,
		voiceMgr:     vm,
		orch:         orch,
		world:        world,
		mic:          mic,
		ipcConnected: ipcConnected,
		onConfigSave: onConfigSave,
		wsConns:      make(map[*websocket.Conn]bool),
		upgrader: websocket.Upgrader{
			CheckOrigin: func(r *http.Request) bool { return true },
		},
	}
}

func (s *Server) BroadcastWS(msgType string, data any) {
	payload, err := json.Marshal(map[string]any{
		"type": msgType,
		"data": data,
	})
	if err != nil {
		return
	}
	s.wsMu.Lock()
	defer s.wsMu.Unlock()
	for c := range s.wsConns {
		_ = c.SetWriteDeadline(time.Now().Add(2 * time.Second))
		if err := c.WriteMessage(websocket.TextMessage, payload); err != nil {
			_ = c.Close()
			delete(s.wsConns, c)
		}
	}
}

func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()

	sub, _ := fs.Sub(staticFS, "static")
	fileServer := http.FileServer(http.FS(sub))

	mux.HandleFunc("/ws", s.handleWS)
	mux.HandleFunc("/api/health", s.handleHealth)
	mux.HandleFunc("/api/shutdown", s.handleShutdown)
	mux.HandleFunc("/api/config", s.handleConfig)
	mux.HandleFunc("/api/mics", s.handleMics)
	mux.HandleFunc("/api/mic/test", s.handleMicTest)
	mux.HandleFunc("/api/keys", s.handleKeys)
	mux.HandleFunc("/api/keys/", s.handleKeyByID)
	mux.HandleFunc("/api/providers/", s.handleProviderByID)
	mux.HandleFunc("/api/routing", s.handleRouting)
	mux.HandleFunc("/api/voices", s.handleVoices)
	mux.HandleFunc("/api/voices/", s.handleVoiceByID)
	mux.HandleFunc("/api/npcs", s.handleNPCs)
	mux.HandleFunc("/api/npcs/", s.handleNPCByID)
	mux.HandleFunc("/api/memories/", s.handleMemoryByID)
	mux.HandleFunc("/api/dialogue/text", s.handleTextDialogue)
	mux.HandleFunc("/api/world/event", s.handleWorldEvent)
	mux.HandleFunc("/api/world/feed", s.handleWorldFeed)
	mux.HandleFunc("/api/world/feed/", s.handleFeedAction)
	mux.HandleFunc("/api/world/news", s.handleWorldNews)
	mux.HandleFunc("/api/world/gossip", s.handleWorldGossip)
	mux.HandleFunc("/api/phone/messages", s.handlePhoneMessages)

	mux.Handle("/", fileServer)
	return withCORS(mux)
}

func (s *Server) handleWS(w http.ResponseWriter, r *http.Request) {
	c, err := s.upgrader.Upgrade(w, r, nil)
	if err != nil {
		return
	}
	s.wsMu.Lock()
	s.wsConns[c] = true
	s.wsMu.Unlock()

	connected := false
	if s.ipcConnected != nil {
		connected = s.ipcConnected()
	}
	_ = c.WriteJSON(map[string]any{"type": "ipc_status", "data": map[string]bool{"connected": connected}})
	_ = c.WriteJSON(map[string]any{"type": "hud_state", "data": s.orch.CurrentHUD()})

	for {
		if _, _, err := c.ReadMessage(); err != nil {
			s.wsMu.Lock()
			delete(s.wsConns, c)
			s.wsMu.Unlock()
			_ = c.Close()
			return
		}
	}
}

func (s *Server) SetShutdownHook(fn func()) {
	s.onShutdown = fn
}

func (s *Server) handleHealth(w http.ResponseWriter, r *http.Request) {
	connected := false
	if s.ipcConnected != nil {
		connected = s.ipcConnected()
	}
	writeJSON(w, 200, map[string]any{
		"status":        "ok",
		"version":       "1.3.0",
		"service":       "leonida-daemon",
		"ipc_connected": connected,
		"hud":           s.orch.CurrentHUD(),
		"tts":           s.voiceMgr.StatusSnapshot(),
	})
}

func (s *Server) handleShutdown(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	writeJSON(w, 200, map[string]any{"shutting_down": true})
	if s.onShutdown != nil {
		go func() {
			time.Sleep(40 * time.Millisecond)
			s.onShutdown()
		}()
	}
}

func (s *Server) handleConfig(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodGet {
		writeJSON(w, 200, s.orch.Config())
		return
	}
	if r.Method == http.MethodPost {
		var patch map[string]any
		if err := json.NewDecoder(r.Body).Decode(&patch); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		cur := s.orch.Config()
		rawCur, _ := json.Marshal(cur)
		var merged map[string]any
		_ = json.Unmarshal(rawCur, &merged)
		for k, v := range patch {
			merged[k] = v
		}
		rawNew, _ := json.Marshal(merged)
		var next config.RuntimeConfig
		if err := json.Unmarshal(rawNew, &next); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		_ = next.Validate()
		s.orch.UpdateConfig(next)
		if s.onConfigSave != nil {
			s.onConfigSave(next)
		}
		writeJSON(w, 200, next)
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleMics(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, 200, map[string]any{"devices": audio.ListMicrophones()})
}

func (s *Server) handleMicTest(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	go func() {
		s.orch.HandlePTTStart(&pipeline.WorldNPCInfo{Name: "Teste de Microfone", Signature: "mic_test"})
		time.Sleep(2 * time.Second)
		s.orch.CancelActive()
	}()
	writeJSON(w, 200, map[string]any{"testing": true})
}

func (s *Server) handleKeys(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodGet {
		writeJSON(w, 200, s.pool.Snapshot())
		return
	}
	if r.Method == http.MethodPost {
		var body struct {
			ProviderID string `json:"provider_id"`
			Label      string `json:"label"`
			APIKey     string `json:"api_key"`
		}
		if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		k, err := s.pool.AddKey(body.ProviderID, body.Label, body.APIKey)
		if err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		s.BroadcastWS("key_health", s.pool.Snapshot())
		writeJSON(w, 201, k)
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleKeyByID(w http.ResponseWriter, r *http.Request) {
	trimmed := strings.TrimPrefix(r.URL.Path, "/api/keys/")
	parts := strings.Split(strings.Trim(trimmed, "/"), "/")
	id, err := strconv.ParseInt(parts[0], 10, 64)
	if err != nil {
		writeErr(w, 400, "invalid key id")
		return
	}
	if len(parts) == 2 && parts[1] == "toggle" && r.Method == http.MethodPost {
		var body struct {
			Enabled bool `json:"enabled"`
		}
		_ = json.NewDecoder(r.Body).Decode(&body)
		if err := s.pool.ToggleKey(id, body.Enabled); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		s.BroadcastWS("key_health", s.pool.Snapshot())
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	if r.Method == http.MethodDelete {
		if err := s.pool.DeleteKey(id); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		s.BroadcastWS("key_health", s.pool.Snapshot())
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleProviderByID(w http.ResponseWriter, r *http.Request) {
	trimmed := strings.TrimPrefix(r.URL.Path, "/api/providers/")
	parts := strings.Split(strings.Trim(trimmed, "/"), "/")
	if len(parts) == 0 || parts[0] == "" {
		writeErr(w, 400, "missing provider id")
		return
	}
	provID := parts[0]
	if len(parts) == 2 && parts[1] == "models" && r.Method == http.MethodGet {
		ctx, cancel := context.WithTimeout(r.Context(), 14*time.Second)
		defer cancel()
		models, err := s.pool.DiscoverModels(ctx, provID)
		if err != nil {
			writeErr(w, 502, err.Error())
			return
		}
		writeJSON(w, 200, map[string]any{"provider_id": provID, "models": models})
		return
	}
	if len(parts) == 1 && r.Method == http.MethodPost {
		var body struct {
			BaseURL      string `json:"base_url"`
			DefaultModel string `json:"default_model"`
			Enabled      bool   `json:"enabled"`
		}
		if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		if err := s.pool.UpdateProvider(provID, body.BaseURL, body.DefaultModel, body.Enabled); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		s.BroadcastWS("key_health", s.pool.Snapshot())
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleRouting(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	var rr pool.RoleRoute
	if err := json.NewDecoder(r.Body).Decode(&rr); err != nil {
		writeErr(w, 400, err.Error())
		return
	}
	if err := s.pool.UpdateRoleRoute(rr); err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	s.BroadcastWS("key_health", s.pool.Snapshot())
	writeJSON(w, 200, map[string]bool{"ok": true})
}

func (s *Server) handleVoices(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodGet {
		v, err := s.store.ListVoices()
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]any{"voices": v, "custom_dir": s.voiceMgr.CustomDir()})
		return
	}
	if r.Method == http.MethodPost {
		var vp memory.VoiceProfile
		if err := json.NewDecoder(r.Body).Decode(&vp); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		if vp.ID == "" {
			vp.ID = "custom_" + strconv.FormatInt(time.Now().UnixNano(), 36)
		}
		vp.IsCustom = true
		if err := s.store.UpsertVoice(vp); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 201, vp)
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleVoiceByID(w http.ResponseWriter, r *http.Request) {
	trimmed := strings.TrimPrefix(r.URL.Path, "/api/voices/")
	parts := strings.Split(strings.Trim(trimmed, "/"), "/")
	id := parts[0]
	if len(parts) == 2 && parts[1] == "preview" {
		txt := r.URL.Query().Get("text")
		ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
		defer cancel()
		wav, err := s.voiceMgr.PreviewVoice(ctx, id, txt)
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		w.Header().Set("Content-Type", "audio/wav")
		w.WriteHeader(200)
		_, _ = w.Write(wav)
		return
	}
	if r.Method == http.MethodDelete {
		if err := s.store.DeleteVoice(id); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleNPCs(w http.ResponseWriter, r *http.Request) {
	list, err := s.store.ListNPCs(100)
	if err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	writeJSON(w, 200, map[string]any{"npcs": list})
}

func (s *Server) handleNPCByID(w http.ResponseWriter, r *http.Request) {
	trimmed := strings.TrimPrefix(r.URL.Path, "/api/npcs/")
	parts := strings.Split(strings.Trim(trimmed, "/"), "/")
	id := parts[0]
	if len(parts) == 1 && r.Method == http.MethodGet {
		npc, err := s.store.GetNPC(id)
		if err != nil {
			writeErr(w, 404, "npc not found")
			return
		}
		mems, _ := s.store.ListMemories(npc.ID, 50)
		turns, _ := s.store.RecentTurns(npc.ID, 12)
		writeJSON(w, 200, map[string]any{"npc": npc, "memories": mems, "turns": turns})
		return
	}
	if len(parts) == 2 && parts[1] == "voice" && r.Method == http.MethodPost {
		var body struct {
			VoiceProfileID string `json:"voice_profile_id"`
		}
		_ = json.NewDecoder(r.Body).Decode(&body)
		if err := s.store.SetNPCVoice(id, body.VoiceProfileID); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	if len(parts) == 2 && parts[1] == "memories" && r.Method == http.MethodPost {
		var body struct {
			Content    string `json:"content"`
			Importance int    `json:"importance"`
		}
		_ = json.NewDecoder(r.Body).Decode(&body)
		memID, err := s.store.AddMemory(id, "player", "player", body.Content, body.Importance, 0.0, "manual")
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 201, map[string]any{"id": memID})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleMemoryByID(w http.ResponseWriter, r *http.Request) {
	idStr := strings.Trim(strings.TrimPrefix(r.URL.Path, "/api/memories/"), "/")
	id, err := strconv.ParseInt(idStr, 10, 64)
	if err != nil {
		writeErr(w, 400, "invalid memory id")
		return
	}
	if r.Method == http.MethodDelete {
		if err := s.store.DeleteMemory(id); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	if r.Method == http.MethodPut {
		var body struct {
			Content    string `json:"content"`
			Importance int    `json:"importance"`
		}
		_ = json.NewDecoder(r.Body).Decode(&body)
		if err := s.store.UpdateMemory(id, body.Content, body.Importance); err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]bool{"ok": true})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func (s *Server) handleTextDialogue(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	var body struct {
		Text  string `json:"text"`
		NPCID string `json:"npc_id"`
	}
	if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
		writeErr(w, 400, err.Error())
		return
	}
	go s.orch.HandleTextChat(body.Text, body.NPCID)
	writeJSON(w, 202, map[string]bool{"queued": true})
}

func (s *Server) handleWorldEvent(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	var ev memory.WorldEvent
	if err := json.NewDecoder(r.Body).Decode(&ev); err != nil {
		writeErr(w, 400, err.Error())
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 15*time.Second)
	defer cancel()
	out, err := s.world.ProcessWorldEvent(ctx, ev)
	if err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	writeJSON(w, 201, out)
}

func (s *Server) handleWorldFeed(w http.ResponseWriter, r *http.Request) {
	posts, err := s.store.ListSocialPosts(40)
	if err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	writeJSON(w, 200, map[string]any{"posts": posts})
}

func (s *Server) handleFeedAction(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, 405, "method not allowed")
		return
	}
	trimmed := strings.TrimPrefix(r.URL.Path, "/api/world/feed/")
	parts := strings.Split(strings.Trim(trimmed, "/"), "/")
	if len(parts) != 2 {
		writeErr(w, 400, "invalid path")
		return
	}
	id, err := strconv.ParseInt(parts[0], 10, 64)
	if err != nil {
		writeErr(w, 400, "invalid post id")
		return
	}
	switch parts[1] {
	case "like":
		post, err := s.store.ToggleLikePost(id)
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, post)
	case "comment":
		var body struct {
			Body string `json:"body"`
		}
		_ = json.NewDecoder(r.Body).Decode(&body)
		c, err := s.store.AddSocialComment(id, "player", "Você", body.Body)
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 201, c)
	default:
		writeErr(w, 404, "unknown action")
	}
}

func (s *Server) handleWorldNews(w http.ResponseWriter, r *http.Request) {
	articles, err := s.store.ListNewsArticles(30)
	if err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	writeJSON(w, 200, map[string]any{"articles": articles})
}

func (s *Server) handleWorldGossip(w http.ResponseWriter, r *http.Request) {
	gossip, err := s.store.ListGossipGraph(20)
	if err != nil {
		writeErr(w, 500, err.Error())
		return
	}
	writeJSON(w, 200, map[string]any{"gossip": gossip})
}

func (s *Server) handlePhoneMessages(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodGet {
		npcID := r.URL.Query().Get("npc_id")
		msgs, err := s.store.ListPhoneMessages(npcID, 50)
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 200, map[string]any{"messages": msgs})
		return
	}
	if r.Method == http.MethodPost {
		var body struct {
			NPCID string `json:"npc_id"`
			Body  string `json:"body"`
		}
		if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
			writeErr(w, 400, err.Error())
			return
		}
		ctx, cancel := context.WithTimeout(r.Context(), 15*time.Second)
		defer cancel()
		pMsg, npcMsg, err := s.world.HandlePlayerSMS(ctx, body.NPCID, body.Body)
		if err != nil {
			writeErr(w, 500, err.Error())
			return
		}
		writeJSON(w, 201, map[string]any{"player_msg": pMsg, "npc_msg": npcMsg})
		return
	}
	writeErr(w, 405, "method not allowed")
}

func writeJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(v)
}

func writeErr(w http.ResponseWriter, code int, msg string) {
	writeJSON(w, code, map[string]string{"error": msg})
}

func withCORS(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Access-Control-Allow-Origin", "*")
		w.Header().Set("Access-Control-Allow-Headers", "Content-Type")
		w.Header().Set("Access-Control-Allow-Methods", "GET,POST,PUT,DELETE,OPTIONS")
		if r.Method == http.MethodOptions {
			w.WriteHeader(204)
			return
		}
		next.ServeHTTP(w, r)
	})
}
