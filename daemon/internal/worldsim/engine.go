package worldsim

import (
	"context"
	"encoding/json"
	"fmt"
	"math/rand"
	"strings"
	"sync"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/ai/llm"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/pool"
	"github.com/haruzitz/leonida-alive/daemon/internal/ai/tts"
	"github.com/haruzitz/leonida-alive/daemon/internal/memory"
	"github.com/haruzitz/leonida-alive/daemon/internal/pipeline"
)

const MaxWorldSimPayloadBytes = 7500 // Strictly < 8 KB for VISE Luau event bus safety

// Engine runs organic living-world simulation: NPC↔NPC street chatter, gossip graph propagation,
// LeonidaGram social feed, Leonida News bulletins, and persistent NPC SMS/ally actions.
type Engine struct {
	store     *memory.Store
	pool      *pool.Pool
	llmRouter *llm.Router
	voiceMgr  *tts.VoiceManager
	orch      *pipeline.Orchestrator

	mu             sync.Mutex
	lastAmbientAt  time.Time
	onPhone        func(kind string, payload any)
	onWorldSim     func(summary map[string]any)
	onAction       func(npcHandle uint32, npcID, action, mood string)
	onActionTarget func(npcHandle, targetHandle uint32, npcID, action, mood string)
}

func NewEngine(store *memory.Store, p *pool.Pool, llmR *llm.Router, orch *pipeline.Orchestrator) *Engine {
	return &Engine{
		store:     store,
		pool:      p,
		llmRouter: llmR,
		orch:      orch,
	}
}

func (e *Engine) SetVoiceManager(vm *tts.VoiceManager) {
	e.mu.Lock()
	e.voiceMgr = vm
	e.mu.Unlock()
}

// MinAmbientInterval maps CityLifeDensity (1..100%) to a strict 180s..90s cooldown so worldsim never spams APIs.
func MinAmbientInterval(density int) time.Duration {
	if density <= 0 {
		return 0
	}
	if density > 100 {
		density = 100
	}
	sec := 180 - (density*90)/100
	if sec < 90 {
		sec = 90
	}
	return time.Duration(sec) * time.Second
}

func (e *Engine) SetCallbacks(
	onPhone func(kind string, payload any),
	onWorldSim func(summary map[string]any),
	onAction func(npcHandle uint32, npcID, action, mood string),
) {
	e.mu.Lock()
	e.onPhone = onPhone
	e.onWorldSim = onWorldSim
	e.onAction = onAction
	e.mu.Unlock()
}

func (e *Engine) SetTargetActionCallback(fn func(npcHandle, targetHandle uint32, npcID, action, mood string)) {
	e.mu.Lock()
	e.onActionTarget = fn
	e.mu.Unlock()
}

func (e *Engine) Run(ctx context.Context) {
	ticker := time.NewTicker(12 * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			e.Step(ctx)
		}
	}
}

// Step performs one simulation tick gated by a hard 90-180s interval + active nearby NPC presence + Token Bucket.
func (e *Engine) Step(ctx context.Context) {
	cfg := e.orch.Config()
	if cfg.CityLifeDensity <= 0 || e.orch.IsBusyForAmbient() {
		return
	}
	minGap := MinAmbientInterval(cfg.CityLifeDensity)

	e.mu.Lock()
	if !e.lastAmbientAt.IsZero() && time.Since(e.lastAmbientAt) < minGap {
		e.mu.Unlock()
		return
	}
	e.mu.Unlock()

	snap := e.orch.LatestWorld()
	if len(snap.NearbyNPCs) == 0 {
		// Do not burn LLM quota when no pedestrians are nearby or game is disconnected
		return
	}
	if !e.pool.AllowAmbientCall() {
		return
	}

	e.mu.Lock()
	e.lastAmbientAt = time.Now()
	e.mu.Unlock()

	choice := rand.Intn(100)
	switch {
	case choice < 50:
		e.runAmbientChatter(ctx)
	case choice < 75:
		e.propagateExistingGossip()
	default:
		e.generateAmbientSocialPost(ctx)
	}
	e.broadcastSnapshot()
}

// ProcessWorldEvent ingests an in-game event (shootout, chase, crime, help, party) from the ASI,
// creates witness memories, starts a gossip graph, and publishes LeonidaGram / Leonida News reactions.
func (e *Engine) ProcessWorldEvent(ctx context.Context, ev memory.WorldEvent) (map[string]any, error) {
	if ev.Zone == "" {
		ev.Zone = "Vice City"
	}
	id, err := e.store.AddWorldEvent(ev)
	if err != nil {
		return nil, err
	}
	ev.ID = id

	npcs, _ := e.store.ListNPCs(12)
	var origin memory.NPC
	if len(npcs) > 0 {
		origin = npcs[0]
	} else {
		origin, _ = e.store.UpsertNPC(memory.NPC{
			ID:            "npc_testemunha_1",
			SignatureHash: "witness_default",
			Name:          "Testemunha Local",
			Occupation:    "Morador",
			LastZone:      ev.Zone,
		})
	}

	_, _ = e.store.AddMemory(origin.ID, "event", fmt.Sprintf("ev_%d", id),
		fmt.Sprintf("Presenciou %s em %s: %s", ev.EventType, ev.Zone, ev.Summary), min(10, ev.Severity+4), -0.4, "direct")

	// Start gossip chain
	gossip, _ := e.store.CreateGossipEvent(memory.GossipEvent{
		LinkedEventID: id,
		OriginNPCID:   origin.ID,
		OriginNPCName: origin.Name,
		Topic:         ev.EventType,
		Summary:       ev.Summary,
		Severity:      ev.Severity,
	})
	if len(npcs) >= 2 {
		_, _ = e.store.AddGossipEdge(memory.GossipEdge{
			GossipID:      gossip.ID,
			SourceNPCID:   origin.ID,
			SourceNPCName: origin.Name,
			TargetNPCID:   npcs[1].ID,
			TargetNPCName: npcs[1].Name,
			HopCount:      1,
			DistortedText: fmt.Sprintf("Ouviu dizer de %s que rolou %s pesado em %s!", origin.Name, ev.EventType, ev.Zone),
			Believability: 0.90,
		})
		_, _ = e.store.AddMemory(npcs[1].ID, "event", fmt.Sprintf("ev_%d", id),
			fmt.Sprintf("Fofoca de %s: %s em %s", origin.Name, ev.Summary, ev.Zone), 6, -0.2, "gossip")
	}

	// Reactive LeonidaGram post
	postBody := e.draftSocialText(ctx, origin, ev)
	post, _ := e.store.CreateSocialPost(memory.SocialPost{
		AuthorNPCID:   origin.ID,
		AuthorName:    origin.Name,
		Handle:        makeHandle(origin.Name),
		Body:          postBody,
		Zone:          ev.Zone,
		HashtagsJSON:  fmt.Sprintf(`["#Leonida","#%s","#%s"]`, strings.ReplaceAll(ev.Zone, " ", ""), ev.EventType),
		Likes:         rand.Intn(45) + ev.Severity*12,
		LinkedEventID: id,
	})
	e.emitPhone("social_post", post)

	// Breaking News on severity >= 3
	var article memory.NewsArticle
	if ev.Severity >= 3 {
		headline, lead, body := e.draftNewsArticle(ctx, ev)
		article, _ = e.store.CreateNewsArticle(memory.NewsArticle{
			Headline:      headline,
			Lead:          lead,
			Body:          body,
			Severity:      ev.Severity,
			Zone:          ev.Zone,
			LinkedEventID: id,
			IsBreaking:    true,
		})
		e.emitPhone("breaking_news", article)
	}

	e.broadcastSnapshot()
	return map[string]any{
		"event":   ev,
		"gossip":  gossip,
		"post":    post,
		"article": article,
	}, nil
}

// HandlePlayerSMS handles a text message from the player in the phone / Dashboard and generates an in-character NPC reply + optional ally command.
func (e *Engine) HandlePlayerSMS(ctx context.Context, npcID, body string) (memory.PhoneMessage, memory.PhoneMessage, error) {
	npc, err := e.store.GetNPC(npcID)
	if err != nil {
		return memory.PhoneMessage{}, memory.PhoneMessage{}, err
	}
	playerMsg, err := e.store.AddPhoneMessage(npc.ID, npc.Name, "player", body)
	if err != nil {
		return memory.PhoneMessage{}, memory.PhoneMessage{}, err
	}

	// Check for ally intent directly or via LLM
	lower := strings.ToLower(body)
	action := "nenhuma"
	switch {
	case strings.Contains(lower, "segue") || strings.Contains(lower, "vem comigo") || strings.Contains(lower, "encontro"):
		action = "follow"
	case strings.Contains(lower, "entra no carro") || strings.Contains(lower, "carona"):
		action = "enter_vehicle"
	case strings.Contains(lower, "ajuda") || strings.Contains(lower, "ataca") || strings.Contains(lower, "protege"):
		action = "attack"
	case strings.Contains(lower, "dispensa") || strings.Contains(lower, "pode ir"):
		action = "cancel"
	}

	replyText := ""
	res, llmErr := e.llmRouter.CompleteRole(ctx, "fast_router", []llm.Message{
		{Role: "system", Content: fmt.Sprintf("Você é %s (%s) respondendo um SMS no celular em Leonida (PT-BR informal, máx 2 frases curtas). Relação: %s.", npc.Name, npc.Occupation, npc.StatusLabel)},
		{Role: "user", Content: body},
	}, 0.8, 90)
	if llmErr == nil && strings.TrimSpace(res.Text) != "" {
		replyText, _ = pipeline.ExtractTags(res.Text)
	}
	if replyText == "" {
		if action != "nenhuma" {
			replyText = "Fechado! Tô indo aí agora, fica de olho."
		} else {
			replyText = fmt.Sprintf("Tô por %s agora. Qualquer coisa me chama!", npc.LastZone)
		}
	}

	npcMsg, err := e.store.AddPhoneMessage(npc.ID, npc.Name, "npc", replyText)
	if err == nil {
		e.emitPhone("sms", npcMsg)
	}
	if action != "nenhuma" {
		e.mu.Lock()
		cb := e.onAction
		e.mu.Unlock()
		if cb != nil {
			cb(0, npc.ID, action, npc.CurrentMood)
		}
	}
	_, _ = e.store.AddMemory(npc.ID, "player", "player", fmt.Sprintf("Trocou SMS: jogador pediu '%s' e respondi '%s'.", body, replyText), 5, 0.3, "direct")
	_ = e.store.AdjustRelationship(npc.ID, 1.5, 1.0, 0, 0, 2.0)
	return playerMsg, npcMsg, err
}

func (e *Engine) runAmbientChatter(ctx context.Context) {
	if e.orch.IsBusyForAmbient() {
		return
	}
	snap := e.orch.LatestWorld()
	zone := snap.PlayerZone
	if zone == "" {
		zone = "Vice Beach"
	}

	var a, b memory.NPC
	var handleA, handleB uint32
	hasLivePair := false

	// Pick 2 real nearby human NPCs on foot close to each other (<= 14m apart) and within 24m of player
	bestDist2 := 1e9
	for i := 0; i < len(snap.NearbyNPCs); i++ {
		w1 := snap.NearbyNPCs[i]
		if w1.InVehicle || w1.Distance > 24.0 {
			continue
		}
		for j := i + 1; j < len(snap.NearbyNPCs); j++ {
			w2 := snap.NearbyNPCs[j]
			if w2.InVehicle || w2.Distance > 24.0 || w2.Handle == w1.Handle {
				continue
			}
			dx := w1.X - w2.X
			dy := w1.Y - w2.Y
			d2 := dx*dx + dy*dy
			if d2 <= 196.0 && d2 < bestDist2 {
				bestDist2 = d2
				a = e.orch.EnsureWorldNPC(w1, zone)
				b = e.orch.EnsureWorldNPC(w2, zone)
				handleA = w1.Handle
				handleB = w2.Handle
				hasLivePair = (handleA != 0 && handleB != 0)
			}
		}
	}

	if !hasLivePair {
		npcs, err := e.store.ListNPCs(8)
		if err != nil || len(npcs) < 2 {
			return
		}
		a = npcs[0]
		b = npcs[1]
		if snap.PlayerZone == "" && a.LastZone != "" {
			zone = a.LastZone
		}
	}

	gossipHint := ""
	if gs, err := e.store.ListGossipGraph(1); err == nil && len(gs) > 0 {
		gossipHint = " Rumor recente na cidade: " + gs[0].Summary + "."
	}

	prompt := fmt.Sprintf("Gere um diálogo espontâneo de rua (2 falas naturais e curtas, 1 frase cada, em PT-BR) entre %s (%s) e %s (%s) em %s (clima %s, hora %s).%s Retorne APENAS JSON: {\"fala_a\":\"...\",\"fala_b\":\"...\"}.",
		a.Name, a.Occupation, b.Name, b.Occupation, zone, snap.Weather, snap.GameTime, gossipHint)

	res, err := e.llmRouter.CompleteRole(ctx, "ambient_chatter", []llm.Message{
		{Role: "system", Content: "Responda apenas JSON válido e natural em português brasileiro falado, sem markdown."},
		{Role: "user", Content: prompt},
	}, 0.85, 160)
	if err != nil {
		return
	}
	var parsed struct {
		FalaA string `json:"fala_a"`
		FalaB string `json:"fala_b"`
	}
	clean := strings.TrimSpace(res.Text)
	clean = strings.TrimPrefix(clean, "```json")
	clean = strings.TrimPrefix(clean, "```")
	clean = strings.TrimSuffix(clean, "```")
	if json.Unmarshal([]byte(strings.TrimSpace(clean)), &parsed) != nil || strings.TrimSpace(parsed.FalaA) == "" {
		return
	}

	_ = e.store.UpdateNPCState(a.ID, "neutro", parsed.FalaA, zone)
	_ = e.store.UpdateNPCState(b.ID, "neutro", parsed.FalaB, zone)
	e.orch.RecordAmbientConversation(zone, a.Name, parsed.FalaA, b.Name, parsed.FalaB)

	// Speak out loud in 3D spatial audio at P2 priority when both NPCs are physically nearby & ambient voice is enabled!
	if !hasLivePair || !e.orch.Config().AmbientVoiceEnabled || e.orch.IsBusyForAmbient() {
		return
	}

	p2Ctx, cancelP2 := e.orch.BeginAmbientSession(ctx)
	defer func() {
		cancelP2()
		e.orch.FinishAmbientHUD()
	}()

	e.mu.Lock()
	targetCb := e.onActionTarget
	e.mu.Unlock()
	if targetCb != nil {
		targetCb(handleA, handleB, a.SignatureHash, "face_entity", "neutro")
		targetCb(handleB, handleA, b.SignatureHash, "face_entity", "neutro")
	}

	if err := e.orch.SpeakAmbientLine(p2Ctx, handleA, a, b.Name, parsed.FalaA, true); err != nil {
		return
	}
	if strings.TrimSpace(parsed.FalaB) != "" && !e.orch.IsBusyForAmbient() {
		_ = e.orch.SpeakAmbientLine(p2Ctx, handleB, b, a.Name, parsed.FalaB, false)
	}
}

func (e *Engine) propagateExistingGossip() {
	graphs, err := e.store.ListGossipGraph(5)
	if err != nil || len(graphs) == 0 {
		return
	}
	npcs, err := e.store.ListNPCs(12)
	if err != nil || len(npcs) < 2 {
		return
	}
	g := graphs[0]
	if len(g.Edges) >= 6 {
		return
	}
	// Pick last reached node and propagate to a fresh NPC
	srcID := g.OriginNPCID
	srcName := g.OriginNPCName
	hop := 1
	if len(g.Edges) > 0 {
		last := g.Edges[len(g.Edges)-1]
		srcID = last.TargetNPCID
		srcName = last.TargetNPCName
		hop = last.HopCount + 1
	}
	for _, cand := range npcs {
		if cand.ID == srcID || cand.ID == g.OriginNPCID {
			continue
		}
		already := false
		for _, ed := range g.Edges {
			if ed.TargetNPCID == cand.ID {
				already = true
				break
			}
		}
		if already {
			continue
		}
		distorted := fmt.Sprintf("[Repassado por %s] Dizem que em %s: %s", srcName, cand.LastZone, g.Summary)
		bel := max(0.35, 0.92-float64(hop)*0.12)
		_, _ = e.store.AddGossipEdge(memory.GossipEdge{
			GossipID:      g.ID,
			SourceNPCID:   srcID,
			SourceNPCName: srcName,
			TargetNPCID:   cand.ID,
			TargetNPCName: cand.Name,
			HopCount:      hop,
			DistortedText: distorted,
			Believability: bel,
		})
		_, _ = e.store.AddMemory(cand.ID, "event", fmt.Sprintf("gossip_%d", g.ID), distorted, 4, -0.1, "gossip")
		break
	}
}

func (e *Engine) generateAmbientSocialPost(ctx context.Context) {
	npcs, err := e.store.ListNPCs(6)
	if err != nil || len(npcs) == 0 {
		return
	}
	author := npcs[rand.Intn(len(npcs))]
	snap := e.orch.LatestWorld()
	zone := snap.PlayerZone
	if zone == "" {
		zone = author.LastZone
	}
	res, err := e.llmRouter.CompleteRole(ctx, "world_social_news", []llm.Message{
		{Role: "system", Content: "Escreva 1 post curto de rede social (máx 180 caracteres) em PT-BR como morador de Leonida/Vice City, com 1 ou 2 hashtags."},
		{Role: "user", Content: fmt.Sprintf("Autor: %s (%s), Bairro: %s, Clima: %s", author.Name, author.Occupation, zone, snap.Weather)},
	}, 0.9, 90)
	if err != nil || strings.TrimSpace(res.Text) == "" {
		return
	}
	post, _ := e.store.CreateSocialPost(memory.SocialPost{
		AuthorNPCID: author.ID,
		AuthorName:  author.Name,
		Handle:      makeHandle(author.Name),
		Body:        strings.TrimSpace(res.Text),
		Zone:        zone,
		Likes:       rand.Intn(28) + 1,
	})
	e.emitPhone("social_post", post)
}

func (e *Engine) draftSocialText(ctx context.Context, author memory.NPC, ev memory.WorldEvent) string {
	res, err := e.llmRouter.CompleteRole(ctx, "world_social_news", []llm.Message{
		{Role: "system", Content: "Escreva um post urgente e realista de rede social em PT-BR (máx 180 chars) reagindo ao evento."},
		{Role: "user", Content: fmt.Sprintf("Autor %s viu '%s' (%s) em %s", author.Name, ev.Summary, ev.EventType, ev.Zone)},
	}, 0.85, 80)
	if err == nil && strings.TrimSpace(res.Text) != "" {
		return strings.TrimSpace(res.Text)
	}
	return fmt.Sprintf("Gente, tá rolando um caos (%s) agora aqui em %s! %s #Leonida #ViceCity", ev.EventType, ev.Zone, ev.Summary)
}

func (e *Engine) draftNewsArticle(ctx context.Context, ev memory.WorldEvent) (string, string, string) {
	res, err := e.llmRouter.CompleteRole(ctx, "world_social_news", []llm.Message{
		{Role: "system", Content: "Você é âncora do Leonida News. Crie JSON {\"headline\":\"...\",\"lead\":\"...\",\"body\":\"...\"} em PT-BR jornalístico."},
		{Role: "user", Content: fmt.Sprintf("Evento severidade %d em %s (%s): %s", ev.Severity, ev.Zone, ev.EventType, ev.Summary)},
	}, 0.6, 220)
	if err == nil {
		clean := strings.TrimSpace(strings.TrimSuffix(strings.TrimPrefix(strings.TrimSpace(res.Text), "```json"), "```"))
		var parsed struct {
			Headline string `json:"headline"`
			Lead     string `json:"lead"`
			Body     string `json:"body"`
		}
		if json.Unmarshal([]byte(clean), &parsed) == nil && parsed.Headline != "" {
			return parsed.Headline, parsed.Lead, parsed.Body
		}
	}
	return fmt.Sprintf("URGENTE em %s: %s mobiliza autoridades", ev.Zone, strings.ToUpper(ev.EventType)),
		ev.Summary,
		fmt.Sprintf("Moradores relataram grande movimentação na região de %s após ocorrência classificada com severidade %d. O Leonida News segue acompanhando.", ev.Zone, ev.Severity)
}

func (e *Engine) emitPhone(kind string, payload any) {
	e.mu.Lock()
	cb := e.onPhone
	e.mu.Unlock()
	if cb != nil {
		cb(kind, payload)
	}
}

func (e *Engine) broadcastSnapshot() {
	e.mu.Lock()
	cb := e.onWorldSim
	e.mu.Unlock()
	if cb == nil {
		return
	}
	cb(e.BuildCompactSnapshot())
}

// BuildCompactSnapshot constructs a lean summary strictly < 8 KB (< 7,500 bytes) so VISE's Luau event bus
// never drops `leonida_alive:world_sim` regardless of how large the SQLite database grows.
func (e *Engine) BuildCompactSnapshot() map[string]any {
	e.mu.Lock()
	vm := e.voiceMgr
	e.mu.Unlock()

	rawNPCs, _ := e.store.ListNPCs(6)
	rawPosts, _ := e.store.ListSocialPosts(5)
	rawNews, _ := e.store.ListNewsArticles(4)
	rawGossip, _ := e.store.ListGossipGraph(4)

	var rawVoices []memory.VoiceProfile
	if vm != nil {
		rawVoices = vm.ListReadyVoices()
	} else {
		allV, _ := e.store.ListVoices()
		for _, v := range allV {
			if v.Provider == "gemini" || v.Provider == "edge_tts" || v.Provider == "elevenlabs" || v.Provider == "inworld" || v.Provider == "openai" {
				rawVoices = append(rawVoices, v)
			}
		}
	}
	if len(rawVoices) > 12 {
		rawVoices = rawVoices[:12]
	}

	npcs := make([]map[string]any, 0, len(rawNPCs))
	for _, n := range rawNPCs {
		npcs = append(npcs, map[string]any{
			"id":               n.ID,
			"signature_hash":   n.SignatureHash,
			"name":             truncateRunes(n.Name, 36),
			"gender":           n.Gender,
			"occupation":       truncateRunes(n.Occupation, 36),
			"current_mood":     n.CurrentMood,
			"last_zone":        truncateRunes(n.LastZone, 28),
			"voice_profile_id": n.VoiceProfileID,
			"current_thought":  truncateRunes(n.CurrentThought, 80),
		})
	}

	posts := make([]map[string]any, 0, len(rawPosts))
	for _, p := range rawPosts {
		posts = append(posts, map[string]any{
			"id":          p.ID,
			"author_name": truncateRunes(p.AuthorName, 32),
			"handle":      truncateRunes(p.Handle, 28),
			"body":        truncateRunes(p.Body, 145),
			"likes":       p.Likes,
			"zone":        truncateRunes(p.Zone, 26),
		})
	}

	news := make([]map[string]any, 0, len(rawNews))
	for _, a := range rawNews {
		lead := a.Lead
		if lead == "" {
			lead = a.Body
		}
		news = append(news, map[string]any{
			"id":       a.ID,
			"headline": truncateRunes(a.Headline, 84),
			"lead":     truncateRunes(lead, 125),
			"zone":     truncateRunes(a.Zone, 26),
			"severity": a.Severity,
		})
	}

	gossip := make([]map[string]any, 0, len(rawGossip))
	for _, g := range rawGossip {
		hops := len(g.Edges)
		if hops < 1 {
			hops = 1
		}
		gossip = append(gossip, map[string]any{
			"id":        g.ID,
			"topic":     truncateRunes(g.Topic, 28),
			"summary":   truncateRunes(g.Summary, 115),
			"hop_count": hops,
		})
	}

	voices := make([]map[string]any, 0, len(rawVoices))
	for _, v := range rawVoices {
		voices = append(voices, map[string]any{
			"id":           v.ID,
			"display_name": truncateRunes(v.DisplayName, 44),
			"provider":     v.Provider,
			"gender":       v.Gender,
		})
	}

	out := map[string]any{
		"npcs":   npcs,
		"posts":  posts,
		"news":   news,
		"gossip": gossip,
		"voices": voices,
	}

	// Hard < 7,500-byte enforcement
	for {
		b, err := json.Marshal(out)
		if err != nil || len(b) <= MaxWorldSimPayloadBytes {
			break
		}
		switch {
		case len(posts) > 2:
			posts = posts[:len(posts)-1]
			out["posts"] = posts
		case len(news) > 2:
			news = news[:len(news)-1]
			out["news"] = news
		case len(gossip) > 2:
			gossip = gossip[:len(gossip)-1]
			out["gossip"] = gossip
		case len(npcs) > 3:
			npcs = npcs[:len(npcs)-1]
			out["npcs"] = npcs
		case len(voices) > 4:
			voices = voices[:len(voices)-1]
			out["voices"] = voices
		default:
			break
		}
	}
	return out
}

func truncateRunes(s string, maxRunes int) string {
	s = strings.TrimSpace(s)
	r := []rune(s)
	if len(r) <= maxRunes {
		return s
	}
	if maxRunes <= 3 {
		return string(r[:maxRunes])
	}
	return string(r[:maxRunes-3]) + "..."
}

func makeHandle(name string) string {
	parts := strings.Fields(strings.ToLower(name))
	if len(parts) == 0 {
		return "@cidadao_leonida"
	}
	var clean []string
	for _, p := range parts {
		p = strings.Trim(p, `"'`)
		if p != "" {
			clean = append(clean, p)
		}
	}
	return "@" + strings.Join(clean, "_")
}
