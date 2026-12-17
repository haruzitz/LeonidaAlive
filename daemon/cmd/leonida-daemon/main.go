package main

import (
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"sync"
	"syscall"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/llm"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/stt"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/tts"
	"github.com/haruzitz/leonida-alive/daemon/internal/audio"
	"github.com/haruzitz/leonida-alive/daemon/internal/config"
	"github.com/haruzitz/leonida-alive/daemon/internal/ipc"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
	"github.com/haruzitz/leonida-alive/daemon/internal/pipeline"
	"github.com/haruzitz/leonida-alive/daemon/internal/web"
	"github.com/haruzitz/leonida-alive/daemon/internal/worldsim"
)

func main() {
	exePath, _ := os.Executable()
	exeDir := filepath.Dir(exePath)

	port := flag.Int("port", 8787, "HTTP/WebSocket dashboard port")
	lan := flag.Bool("lan", false, "Bind dashboard on 0.0.0.0 for phone/second screen")
	dataDirFlag := flag.String("data-dir", "", "Directory for SQLite database and custom voices")
	localesDirFlag := flag.String("locales-dir", "", "Directory for i18n JSON files")
	pipeNameFlag := flag.String("pipe", ipc.PipeName, "Windows Named Pipe path")
	parentPIDFlag := flag.Int("parent-pid", 0, "Parent host process PID to watch for exit")
	flag.Parse()

	dataDir := *dataDirFlag
	if dataDir == "" {
		dataDir = filepath.Join(exeDir, "data")
	}
	localesDir := *localesDirFlag
	if localesDir == "" {
		cand := filepath.Join(exeDir, "locales")
		if _, err := os.Stat(cand); err == nil {
			localesDir = cand
		} else {
			localesDir = filepath.Join(exeDir, "..", "..", "locales")
		}
	}

	dbPath := filepath.Join(dataDir, "leonida_alive.db")
	db, err := memory.OpenDB(dbPath)
	if err != nil {
		log.Fatalf("[LeonidaDaemon] Falha ao abrir SQLite (%s): %v", dbPath, err)
	}
	defer db.Close()

	store := memory.NewStore(db)
	cfg := config.DefaultConfig()
	if ok, err := store.LoadSetting("runtime_config", &cfg); err == nil && ok {
		_ = cfg.Validate()
	}
	if *port != 8787 {
		cfg.HTTPPort = *port
	}
	if *lan {
		cfg.AllowLAN = true
	}

	locales := config.LoadLocales(localesDir)
	keyPool, err := pool.NewPool(db)
	if err != nil {
		log.Fatalf("[LeonidaDaemon] Falha ao iniciar pool de chaves: %v", err)
	}
	keyPool.SetAmbientDensity(cfg.CityLifeDensity)

	llmRouter := llm.NewRouter(keyPool)
	sttRouter := stt.NewRouter(keyPool)
	voiceMgr := tts.NewVoiceManager(store, keyPool, dataDir)
	mic := audio.NewMicRecorder()
	orch := pipeline.NewOrchestrator(cfg, locales, store, keyPool, llmRouter, sttRouter, voiceMgr, mic)
	world := worldsim.NewEngine(store, keyPool, llmRouter, orch)
	world.SetVoiceManager(voiceMgr)

	var pipeSrv *ipc.Server
	var webSrv *web.Server
	var autoEventMu sync.Mutex
	lastAutoEvent := make(map[string]time.Time)

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	var watchOnce sync.Once
	if *parentPIDFlag > 0 {
		watchOnce.Do(func() {
			watchParentProcess(*parentPIDFlag, stop)
		})
	}

	onPipeFrame := func(f ipc.Frame) {
		switch f.Opcode {
		case ipc.OpHelloASI:
			var hello struct {
				ParentPID int    `json:"parent_pid"`
				Version   string `json:"version"`
			}
			_ = json.Unmarshal(f.Payload, &hello)
			if hello.ParentPID > 0 {
				watchOnce.Do(func() {
					watchParentProcess(hello.ParentPID, stop)
				})
			}
			pipeSrv.SendJSON(ipc.OpHelloDaemon, f.CorrID, map[string]any{
				"version":   ipc.DaemonVersion,
				"http_port": cfg.HTTPPort,
				"config":    orch.Config(),
			})
			pipeSrv.SendJSON(ipc.OpKeyHealthPush, 0, keyPool.CompactSnapshot())
			pushWorldSnapshotToPipe(pipeSrv, world)
		case ipc.OpSelfShutdown:
			log.Printf("[IPC] OpSelfShutdown received -> stopping daemon")
			go func() {
				time.Sleep(40 * time.Millisecond)
				stop()
			}()
		case ipc.OpWorldSnapshot:
			var snap pipeline.WorldSnapshot
			if json.Unmarshal(f.Payload, &snap) == nil {
				orch.UpdateWorld(snap)
			}
		case ipc.OpWorldEvent:
			var ev memory.WorldEvent
			if json.Unmarshal(f.Payload, &ev) == nil {
				autoEventMu.Lock()
				prev := lastAutoEvent[ev.EventType]
				if !prev.IsZero() && time.Since(prev) < 90*time.Second {
					autoEventMu.Unlock()
					return
				}
				lastAutoEvent[ev.EventType] = time.Now()
				autoEventMu.Unlock()
				go func() {
					c, cancel := context.WithTimeout(context.Background(), 15*time.Second)
					defer cancel()
					_, _ = world.ProcessWorldEvent(c, ev)
				}()
			}
		case ipc.OpPTTStart:
			var pttReq struct {
				Mode      string                  `json:"mode"`
				Target    *pipeline.WorldNPCInfo  `json:"target,omitempty"`
				Listeners []pipeline.WorldNPCInfo `json:"listeners,omitempty"`
				Handle    uint32                  `json:"handle"`
				Signature string                  `json:"signature"`
				Name      string                  `json:"name"`
				Gender    string                  `json:"gender"`
			}
			if len(f.Payload) > 2 && json.Unmarshal(f.Payload, &pttReq) == nil {
				if pttReq.Target != nil || pttReq.Mode != "" || len(pttReq.Listeners) > 0 {
					go orch.HandlePTTStartWithMode(pttReq.Mode, pttReq.Target, pttReq.Listeners)
				} else if pttReq.Handle != 0 || pttReq.Signature != "" {
					tgt := pipeline.WorldNPCInfo{Handle: pttReq.Handle, Signature: pttReq.Signature, Name: pttReq.Name, Gender: pttReq.Gender}
					go orch.HandlePTTStart(&tgt)
				} else {
					go orch.HandlePTTStart(nil)
				}
			} else {
				go orch.HandlePTTStart(nil)
			}
		case ipc.OpPTTStop:
			go orch.HandlePTTStop()
		case ipc.OpTextChat:
			var msg struct {
				Text      string                  `json:"text"`
				NPCID     string                  `json:"npc_id"`
				Mode      string                  `json:"mode"`
				Listeners []pipeline.WorldNPCInfo `json:"listeners,omitempty"`
			}
			if json.Unmarshal(f.Payload, &msg) == nil {
				go orch.HandleTextChatWithMode(msg.Text, msg.NPCID, msg.Mode, msg.Listeners)
			}
		case ipc.OpVisionFrame:
			var vf struct {
				ImageB64 string `json:"image_b64"`
			}
			if json.Unmarshal(f.Payload, &vf) == nil && vf.ImageB64 != "" {
				orch.SetVisionFrame(vf.ImageB64)
			}
		case ipc.OpCancelSpeech:
			orch.CancelActive()
		case ipc.OpUICommand:
			var cmd struct {
				Cmd     string          `json:"cmd"`
				Payload json.RawMessage `json:"payload"`
			}
			// Also tolerate flat Luau command tables {"cmd":"...","npc_id":"..."}
			if json.Unmarshal(f.Payload, &cmd) == nil {
				rawArg := cmd.Payload
				if len(rawArg) == 0 {
					rawArg = f.Payload
				}
				handleLuauCommand(cmd.Cmd, rawArg, store, keyPool, orch, world, webSrv, pipeSrv)
			}
		}
	}

	onPipeConn := func(connected bool) {
		if webSrv != nil {
			webSrv.BroadcastWS("ipc_status", map[string]bool{"connected": connected})
		}
		if connected {
			pipeSrv.SendJSON(ipc.OpKeyHealthPush, 0, keyPool.CompactSnapshot())
			pushWorldSnapshotToPipe(pipeSrv, world)
		}
	}

	pipeSrv = ipc.NewServer(*pipeNameFlag, onPipeFrame, onPipeConn)

	webSrv = web.NewServer(
		store, keyPool, voiceMgr, orch, world, mic,
		func() bool { return pipeSrv.IsConnected() },
		func(next config.RuntimeConfig) {
			_ = store.SaveSetting("runtime_config", next)
			pipeSrv.SendJSON(ipc.OpConfigPatch, 0, next)
		},
	)
	webSrv.SetShutdownHook(stop)

	orch.SetCallbacks(
		func(st pipeline.HUDState) {
			pipeSrv.SendJSON(ipc.OpHUDStatePush, 0, st)
			webSrv.BroadcastWS("hud_state", st)
		},
		func(npcHandle uint32, npcID, action, mood string) {
			pipeSrv.SendJSON(ipc.OpNPCActionCmd, 0, map[string]any{
				"npc_handle": npcHandle,
				"npc_id":     npcID,
				"action":     action,
				"mood":       mood,
			})
		},
		func(speechID, npcHandle, seq uint32, flags, emotionID uint16, pcm []byte) {
			pipeSrv.SendAudioChunk(speechID, npcHandle, seq, flags, emotionID, pcm)
		},
		func(topic string, payload any) {
			if topic == "stt_result" {
				pipeSrv.SendJSON(ipc.OpSTTResult, 0, payload)
			}
			webSrv.BroadcastWS(topic, payload)
		},
	)

	world.SetCallbacks(
		func(kind string, payload any) {
			msg := map[string]any{"kind": kind, "payload": payload}
			pipeSrv.SendJSON(ipc.OpPhoneSync, 0, msg)
			webSrv.BroadcastWS("phone_sync", msg)
		},
		func(summary map[string]any) {
			pipeSrv.SendJSON(ipc.OpWorldSimPush, 0, summary)
			webSrv.BroadcastWS("world_sim", summary)
		},
		func(npcHandle uint32, npcID, action, mood string) {
			pipeSrv.SendJSON(ipc.OpNPCActionCmd, 0, map[string]any{
				"npc_handle": npcHandle,
				"npc_id":     npcID,
				"action":     action,
				"mood":       mood,
			})
		},
	)

	world.SetTargetActionCallback(func(npcHandle, targetHandle uint32, npcID, action, mood string) {
		pipeSrv.SendJSON(ipc.OpNPCActionCmd, 0, map[string]any{
			"npc_handle":    npcHandle,
			"target_handle": targetHandle,
			"npc_id":        npcID,
			"action":        action,
			"mood":          mood,
		})
	})

	go func() {
		if err := pipeSrv.Run(ctx); err != nil && ctx.Err() == nil {
			log.Printf("[IPC] Pipe loop encerrou: %v", err)
		}
	}()
	go world.Run(ctx)

	bindHost := "127.0.0.1"
	if cfg.AllowLAN {
		bindHost = "0.0.0.0"
	}
	addr := fmt.Sprintf("%s:%d", bindHost, cfg.HTTPPort)
	ln, err := net.Listen("tcp", addr)
	if err != nil {
		log.Fatalf("[Web] Falha ao ouvir em %s: %v", addr, err)
	}

	httpSrv := &http.Server{Handler: webSrv.Handler()}
	go func() {
		log.Printf("[LeonidaDaemon] Dashboard Web ativo em http://%s", addr)
		if err := httpSrv.Serve(ln); err != nil && err != http.ErrServerClosed {
			log.Printf("[Web] Serve error: %v", err)
		}
	}()

	<-ctx.Done()
	shutCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_ = httpSrv.Shutdown(shutCtx)
}

func pushWorldSnapshotToPipe(pipeSrv *ipc.Server, world *worldsim.Engine) {
	pipeSrv.SendJSON(ipc.OpWorldSimPush, 0, world.BuildCompactSnapshot())
}

func handleLuauCommand(cmd string, raw json.RawMessage, store *memory.Store, p *pool.Pool, orch *pipeline.Orchestrator, world *worldsim.Engine, webSrv *web.Server, pipeSrv *ipc.Server) {
	switch cmd {
	case "like_post":
		var b struct {
			PostID int64 `json:"post_id"`
		}
		if json.Unmarshal(raw, &b) == nil {
			_, _ = store.ToggleLikePost(b.PostID)
			pushWorldSnapshotToPipe(pipeSrv, world)
			webSrv.BroadcastWS("world_sim", map[string]bool{"refresh": true})
		}
	case "send_sms":
		var b struct {
			NPCID string `json:"npc_id"`
			Body  string `json:"body"`
		}
		if json.Unmarshal(raw, &b) == nil {
			c, cancel := context.WithTimeout(context.Background(), 15*time.Second)
			defer cancel()
			_, _, _ = world.HandlePlayerSMS(c, b.NPCID, b.Body)
		}
	case "set_density":
		var b struct {
			Density int `json:"density"`
		}
		if json.Unmarshal(raw, &b) == nil {
			cfg := orch.Config()
			cfg.CityLifeDensity = b.Density
			_ = cfg.Validate()
			orch.UpdateConfig(cfg)
			_ = store.SaveSetting("runtime_config", cfg)
			pipeSrv.SendJSON(ipc.OpConfigPatch, 0, cfg)
		}
	case "toggle_ambient_voice":
		var b struct {
			Enabled bool `json:"enabled"`
		}
		if json.Unmarshal(raw, &b) == nil {
			cfg := orch.Config()
			cfg.AmbientVoiceEnabled = b.Enabled
			orch.UpdateConfig(cfg)
			_ = store.SaveSetting("runtime_config", cfg)
			pipeSrv.SendJSON(ipc.OpConfigPatch, 0, cfg)
			webSrv.BroadcastWS("config", cfg)
		}
	case "toggle_vision":
		var b struct {
			Enabled bool `json:"enabled"`
		}
		if json.Unmarshal(raw, &b) == nil {
			cfg := orch.Config()
			cfg.VisionEnabled = b.Enabled
			orch.UpdateConfig(cfg)
			_ = store.SaveSetting("runtime_config", cfg)
			pipeSrv.SendJSON(ipc.OpConfigPatch, 0, cfg)
			webSrv.BroadcastWS("config", cfg)
		}
	case "set_npc_voice":
		var b struct {
			NPCID          string `json:"npc_id"`
			VoiceProfileID string `json:"voice_profile_id"`
		}
		if json.Unmarshal(raw, &b) == nil && b.NPCID != "" && b.VoiceProfileID != "" {
			_ = store.SetNPCVoice(b.NPCID, b.VoiceProfileID)
			pushWorldSnapshotToPipe(pipeSrv, world)
			webSrv.BroadcastWS("world_sim", map[string]bool{"refresh": true})
		}
	case "test_mic":
		go func() {
			orch.HandlePTTStart(&pipeline.WorldNPCInfo{Name: "Teste de Microfone", Signature: "mic_test"})
			time.Sleep(2 * time.Second)
			orch.CancelActive()
		}()
	case "text_chat":
		var b struct {
			Text  string `json:"text"`
			NPCID string `json:"npc_id"`
		}
		if json.Unmarshal(raw, &b) == nil {
			orch.HandleTextChat(b.Text, b.NPCID)
		}
	case "trigger_event":
		var ev memory.WorldEvent
		if json.Unmarshal(raw, &ev) == nil {
			c, cancel := context.WithTimeout(context.Background(), 15*time.Second)
			defer cancel()
			_, _ = world.ProcessWorldEvent(c, ev)
		}
	case "add_memory":
		var b struct {
			NPCID      string `json:"npc_id"`
			Content    string `json:"content"`
			Importance int    `json:"importance"`
		}
		if json.Unmarshal(raw, &b) == nil && b.NPCID != "" && b.Content != "" {
			if b.Importance <= 0 {
				b.Importance = 6
			}
			_, _ = store.AddMemory(b.NPCID, "player", "player", b.Content, b.Importance, 0.0, "manual")
			pushWorldSnapshotToPipe(pipeSrv, world)
			webSrv.BroadcastWS("world_sim", map[string]bool{"refresh": true})
		}
	case "refresh_health":
		snap := p.Snapshot()
		pipeSrv.SendJSON(ipc.OpKeyHealthPush, 0, p.CompactSnapshot())
		pushWorldSnapshotToPipe(pipeSrv, world)
		webSrv.BroadcastWS("key_health", snap)
	}
}
