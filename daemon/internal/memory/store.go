package memory

import (
	"database/sql"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"math"
	"sort"
	"strings"
	"time"
)

type NPC struct {
	ID             string  `json:"id"`
	SignatureHash  string  `json:"signature_hash"`
	Name           string  `json:"name"`
	Gender         string  `json:"gender"`
	AgeBracket     string  `json:"age_bracket"`
	AccentRegion   string  `json:"accent_region"`
	Occupation     string  `json:"occupation"`
	Bio            string  `json:"bio"`
	TraitsJSON     string  `json:"traits_json"`
	RoutineJSON    string  `json:"routine_json"`
	VoiceProfileID string  `json:"voice_profile_id"`
	CurrentMood    string  `json:"current_mood"`
	CurrentThought string  `json:"current_thought"`
	LastZone       string  `json:"last_zone"`
	LastCoordsJSON string  `json:"last_coords_json"`
	IsPinned       bool    `json:"is_pinned"`
	FirstMetAt     int64   `json:"first_met_at"`
	LastSeenAt     int64   `json:"last_seen_at"`
	Friendship     float64 `json:"friendship"`
	Trust          float64 `json:"trust"`
	Fear           float64 `json:"fear"`
	Romance        float64 `json:"romance"`
	Familiarity    float64 `json:"familiarity"`
	StatusLabel    string  `json:"status_label"`
}

type MemoryItem struct {
	ID             int64   `json:"id"`
	NPCID          string  `json:"npc_id"`
	SubjectType    string  `json:"subject_type"`
	SubjectID      string  `json:"subject_id"`
	Content        string  `json:"content"`
	Importance     int     `json:"importance"`
	Valence        float64 `json:"valence"`
	Source         string  `json:"source"`
	DecayScore     float64 `json:"decay_score"`
	CreatedAt      int64   `json:"created_at"`
	LastRecalledAt int64   `json:"last_recalled_at"`
	Score          float64 `json:"score,omitempty"`
}

type Turn struct {
	ID           int64  `json:"id"`
	Speaker      string `json:"speaker"`
	Text         string `json:"text"`
	Emotion      string `json:"emotion"`
	ActionCmd    string `json:"action_cmd"`
	LatencyMs    int64  `json:"latency_ms"`
	ProviderUsed string `json:"provider_used"`
	CreatedAt    int64  `json:"created_at"`
}

type VoiceProfile struct {
	ID              string `json:"id"`
	DisplayName     string `json:"display_name"`
	Provider        string `json:"provider"`
	ProviderVoiceID string `json:"provider_voice_id"`
	StylePrompt     string `json:"style_prompt"`
	Gender          string `json:"gender"`
	AgeBracket      string `json:"age_bracket"`
	Accent          string `json:"accent"`
	CloneWavDir     string `json:"clone_wav_dir"`
	PreviewWavPath  string `json:"preview_wav_path"`
	IsCustom        bool   `json:"is_custom"`
	CreatedAt       int64  `json:"created_at"`
}

type SocialPost struct {
	ID            int64           `json:"id"`
	AuthorNPCID   string          `json:"author_npc_id"`
	AuthorName    string          `json:"author_name"`
	Handle        string          `json:"handle"`
	Body          string          `json:"body"`
	Zone          string          `json:"zone"`
	HashtagsJSON  string          `json:"hashtags_json"`
	Likes         int             `json:"likes"`
	PlayerLiked   bool            `json:"player_liked"`
	LinkedEventID int64           `json:"linked_event_id"`
	CreatedAt     int64           `json:"created_at"`
	Comments      []SocialComment `json:"comments,omitempty"`
}

type SocialComment struct {
	ID         int64  `json:"id"`
	PostID     int64  `json:"post_id"`
	AuthorID   string `json:"author_id"`
	AuthorName string `json:"author_name"`
	Body       string `json:"body"`
	CreatedAt  int64  `json:"created_at"`
}

type NewsArticle struct {
	ID            int64  `json:"id"`
	Headline      string `json:"headline"`
	Lead          string `json:"lead"`
	Body          string `json:"body"`
	Severity      int    `json:"severity"`
	Zone          string `json:"zone"`
	LinkedEventID int64  `json:"linked_event_id"`
	IsBreaking    bool   `json:"is_breaking"`
	ReadAt        int64  `json:"read_at"`
	CreatedAt     int64  `json:"created_at"`
}

type GossipEvent struct {
	ID            int64        `json:"id"`
	LinkedEventID int64        `json:"linked_event_id"`
	OriginNPCID   string       `json:"origin_npc_id"`
	OriginNPCName string       `json:"origin_npc_name"`
	Topic         string       `json:"topic"`
	Summary       string       `json:"summary"`
	Severity      int          `json:"severity"`
	CreatedAt     int64        `json:"created_at"`
	Edges         []GossipEdge `json:"edges,omitempty"`
}

type GossipEdge struct {
	ID            int64   `json:"id"`
	GossipID      int64   `json:"gossip_id"`
	SourceNPCID   string  `json:"source_npc_id"`
	SourceNPCName string  `json:"source_npc_name"`
	TargetNPCID   string  `json:"target_npc_id"`
	TargetNPCName string  `json:"target_npc_name"`
	HopCount      int     `json:"hop_count"`
	DistortedText string  `json:"distorted_text"`
	Believability float64 `json:"believability"`
	PropagatedAt  int64   `json:"propagated_at"`
}

type PhoneMessage struct {
	ID        int64  `json:"id"`
	NPCID     string `json:"npc_id"`
	NPCName   string `json:"npc_name"`
	Sender    string `json:"sender"`
	Body      string `json:"body"`
	Status    string `json:"status"`
	CreatedAt int64  `json:"created_at"`
}

type WorldEvent struct {
	ID          int64  `json:"id"`
	EventType   string `json:"event_type"`
	Zone        string `json:"zone"`
	CoordsJSON  string `json:"coords_json"`
	Summary     string `json:"summary"`
	Severity    int    `json:"severity"`
	WitnessJSON string `json:"witness_npc_ids_json"`
	CreatedAt   int64  `json:"created_at"`
}

type Store struct {
	db *sql.DB
}

func NewStore(db *sql.DB) *Store {
	return &Store{db: db}
}

func (s *Store) DB() *sql.DB {
	return s.db
}

// UpsertNPC creates or updates an NPC record and ensures a default player relationship row exists.
func (s *Store) UpsertNPC(n NPC) (NPC, error) {
	now := time.Now().Unix()
	if n.FirstMetAt == 0 {
		n.FirstMetAt = now
	}
	n.LastSeenAt = now
	if n.TraitsJSON == "" {
		n.TraitsJSON = "[]"
	}
	if n.RoutineJSON == "" {
		n.RoutineJSON = "{}"
	}
	if n.LastCoordsJSON == "" {
		n.LastCoordsJSON = `{"x":0,"y":0,"z":0}`
	}
	if n.CurrentMood == "" {
		n.CurrentMood = "neutro"
	}

	_, err := s.db.Exec(`
INSERT INTO npcs(id,signature_hash,name,gender,age_bracket,accent_region,occupation,bio,traits_json,routine_json,voice_profile_id,current_mood,current_thought,last_zone,last_coords_json,is_pinned,first_met_at,last_seen_at)
VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
ON CONFLICT(id) DO UPDATE SET
    name=CASE WHEN excluded.name != '' THEN excluded.name ELSE npcs.name END,
    gender=CASE WHEN excluded.gender != 'unknown' THEN excluded.gender ELSE npcs.gender END,
    voice_profile_id=CASE WHEN excluded.voice_profile_id != '' THEN excluded.voice_profile_id ELSE npcs.voice_profile_id END,
    current_mood=excluded.current_mood,
    current_thought=CASE WHEN excluded.current_thought != '' THEN excluded.current_thought ELSE npcs.current_thought END,
    last_zone=CASE WHEN excluded.last_zone != '' THEN excluded.last_zone ELSE npcs.last_zone END,
    last_coords_json=excluded.last_coords_json,
    last_seen_at=excluded.last_seen_at
`, n.ID, n.SignatureHash, n.Name, n.Gender, n.AgeBracket, n.AccentRegion, n.Occupation, n.Bio, n.TraitsJSON, n.RoutineJSON, n.VoiceProfileID, n.CurrentMood, n.CurrentThought, n.LastZone, n.LastCoordsJSON, boolToInt(n.IsPinned), n.FirstMetAt, n.LastSeenAt)
	if err != nil {
		return n, err
	}
	_, _ = s.db.Exec(`INSERT OR IGNORE INTO relationships(entity_a,entity_b,friendship,trust,fear,romance,familiarity,status_label,updated_at) VALUES('player',?,0,0,0,0,5,'Desconhecido',?)`, n.ID, now)
	return s.GetNPC(n.ID)
}

func (s *Store) GetNPC(id string) (NPC, error) {
	var n NPC
	var pinned int
	err := s.db.QueryRow(`
SELECT n.id, n.signature_hash, n.name, n.gender, n.age_bracket, n.accent_region, n.occupation, n.bio,
       n.traits_json, n.routine_json, n.voice_profile_id, n.current_mood, n.current_thought,
       n.last_zone, n.last_coords_json, n.is_pinned, n.first_met_at, n.last_seen_at,
       COALESCE(r.friendship,0), COALESCE(r.trust,0), COALESCE(r.fear,0), COALESCE(r.romance,0), COALESCE(r.familiarity,0), COALESCE(r.status_label,'Desconhecido')
FROM npcs n
LEFT JOIN relationships r ON r.entity_a='player' AND r.entity_b=n.id
WHERE n.id = ? OR n.signature_hash = ?
LIMIT 1`, id, id).Scan(
		&n.ID, &n.SignatureHash, &n.Name, &n.Gender, &n.AgeBracket, &n.AccentRegion, &n.Occupation, &n.Bio,
		&n.TraitsJSON, &n.RoutineJSON, &n.VoiceProfileID, &n.CurrentMood, &n.CurrentThought,
		&n.LastZone, &n.LastCoordsJSON, &pinned, &n.FirstMetAt, &n.LastSeenAt,
		&n.Friendship, &n.Trust, &n.Fear, &n.Romance, &n.Familiarity, &n.StatusLabel,
	)
	n.IsPinned = pinned != 0
	return n, err
}

func (s *Store) ListNPCs(limit int) ([]NPC, error) {
	if limit <= 0 {
		limit = 100
	}
	rows, err := s.db.Query(`
SELECT n.id, n.signature_hash, n.name, n.gender, n.age_bracket, n.accent_region, n.occupation, n.bio,
       n.traits_json, n.routine_json, n.voice_profile_id, n.current_mood, n.current_thought,
       n.last_zone, n.last_coords_json, n.is_pinned, n.first_met_at, n.last_seen_at,
       COALESCE(r.friendship,0), COALESCE(r.trust,0), COALESCE(r.fear,0), COALESCE(r.romance,0), COALESCE(r.familiarity,0), COALESCE(r.status_label,'Desconhecido')
FROM npcs n
LEFT JOIN relationships r ON r.entity_a='player' AND r.entity_b=n.id
ORDER BY n.is_pinned DESC, n.last_seen_at DESC
LIMIT ?`, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]NPC, 0)
	for rows.Next() {
		var n NPC
		var pinned int
		if err := rows.Scan(
			&n.ID, &n.SignatureHash, &n.Name, &n.Gender, &n.AgeBracket, &n.AccentRegion, &n.Occupation, &n.Bio,
			&n.TraitsJSON, &n.RoutineJSON, &n.VoiceProfileID, &n.CurrentMood, &n.CurrentThought,
			&n.LastZone, &n.LastCoordsJSON, &pinned, &n.FirstMetAt, &n.LastSeenAt,
			&n.Friendship, &n.Trust, &n.Fear, &n.Romance, &n.Familiarity, &n.StatusLabel,
		); err != nil {
			return nil, err
		}
		n.IsPinned = pinned != 0
		out = append(out, n)
	}
	return out, rows.Err()
}

func (s *Store) UpdateNPCState(npcID, mood, thought, zone string) error {
	now := time.Now().Unix()
	_, err := s.db.Exec(`
UPDATE npcs SET
    current_mood = CASE WHEN ? != '' THEN ? ELSE current_mood END,
    current_thought = CASE WHEN ? != '' THEN ? ELSE current_thought END,
    last_zone = CASE WHEN ? != '' THEN ? ELSE last_zone END,
    last_seen_at = ?
WHERE id = ?`, mood, mood, thought, thought, zone, zone, now, npcID)
	return err
}

func (s *Store) SetNPCVoice(npcID, voiceProfileID string) error {
	_, err := s.db.Exec(`UPDATE npcs SET voice_profile_id = ? WHERE id = ?`, voiceProfileID, npcID)
	return err
}

func (s *Store) AdjustRelationship(npcID string, dFriend, dTrust, dFear, dRomance, dFamiliarity float64) error {
	now := time.Now().Unix()
	_, err := s.db.Exec(`INSERT OR IGNORE INTO relationships(entity_a,entity_b,friendship,trust,fear,romance,familiarity,status_label,updated_at) VALUES('player',?,0,0,0,0,0,'Desconhecido',?)`, npcID, now)
	if err != nil {
		return err
	}
	var f, t, fe, ro, fa float64
	if err := s.db.QueryRow(`SELECT friendship,trust,fear,romance,familiarity FROM relationships WHERE entity_a='player' AND entity_b=?`, npcID).Scan(&f, &t, &fe, &ro, &fa); err != nil {
		return err
	}
	f = clamp(f+dFriend, -100, 100)
	t = clamp(t+dTrust, -100, 100)
	fe = clamp(fe+dFear, 0, 100)
	ro = clamp(ro+dRomance, 0, 100)
	fa = clamp(fa+dFamiliarity, 0, 100)
	label := computeRelLabel(f, t, fe, ro, fa)
	_, err = s.db.Exec(`UPDATE relationships SET friendship=?,trust=?,fear=?,romance=?,familiarity=?,status_label=?,updated_at=? WHERE entity_a='player' AND entity_b=?`,
		f, t, fe, ro, fa, label, now, npcID)
	return err
}

func computeRelLabel(friend, trust, fear, romance, fam float64) string {
	switch {
	case romance >= 65:
		return "Interesse Romântico"
	case fear >= 60:
		return "Amedrontado"
	case friend >= 60 && trust >= 40:
		return "Aliado Próximo"
	case friend <= -45:
		return "Hostil"
	case fam >= 25 && friend >= 15:
		return "Amigo"
	case fam >= 10:
		return "Conhecido"
	default:
		return "Desconhecido"
	}
}

// AddMemory inserts a new memory along with a compact 64-dim trigram vector for fast hybrid recall.
func (s *Store) AddMemory(npcID, subjectType, subjectID, content string, importance int, valence float64, source string) (int64, error) {
	now := time.Now().Unix()
	if importance < 1 {
		importance = 1
	}
	if importance > 10 {
		importance = 10
	}
	vec := encodeTrigramVec(content)
	res, err := s.db.Exec(`INSERT INTO npc_memories(npc_id,subject_type,subject_id,content,importance,valence,source,embedding_blob,decay_score,created_at,last_recalled_at) VALUES(?,?,?,?,?,?,?,?,1.0,?,?)`,
		npcID, subjectType, subjectID, content, importance, valence, source, vec, now, now)
	if err != nil {
		return 0, err
	}
	return res.LastInsertId()
}

func (s *Store) ListMemories(npcID string, limit int) ([]MemoryItem, error) {
	if limit <= 0 {
		limit = 50
	}
	rows, err := s.db.Query(`SELECT id,npc_id,subject_type,subject_id,content,importance,valence,source,decay_score,created_at,last_recalled_at FROM npc_memories WHERE npc_id=? ORDER BY created_at DESC LIMIT ?`, npcID, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]MemoryItem, 0)
	for rows.Next() {
		var m MemoryItem
		if err := rows.Scan(&m.ID, &m.NPCID, &m.SubjectType, &m.SubjectID, &m.Content, &m.Importance, &m.Valence, &m.Source, &m.DecayScore, &m.CreatedAt, &m.LastRecalledAt); err != nil {
			return nil, err
		}
		out = append(out, m)
	}
	return out, rows.Err()
}

func (s *Store) UpdateMemory(id int64, content string, importance int) error {
	vec := encodeTrigramVec(content)
	_, err := s.db.Exec(`UPDATE npc_memories SET content=?, importance=?, embedding_blob=? WHERE id=?`, content, importance, vec, id)
	return err
}

func (s *Store) DeleteMemory(id int64) error {
	_, err := s.db.Exec(`DELETE FROM npc_memories WHERE id=?`, id)
	return err
}

// SearchRelevantMemories performs hybrid FTS5 BM25 + cosine vector + recency + importance ranking in <10ms.
func (s *Store) SearchRelevantMemories(npcID, query string, topK int) ([]MemoryItem, error) {
	if topK <= 0 {
		topK = 5
	}
	candidates := make(map[int64]*MemoryItem)

	// 1. FTS5 lexical match
	ftsQ := sanitizeFTSQuery(query)
	if ftsQ != "" {
		rows, err := s.db.Query(`
SELECT m.id, m.npc_id, m.subject_type, m.subject_id, m.content, m.importance, m.valence, m.source, m.decay_score, m.created_at, m.last_recalled_at,
       bm25(npc_memories_fts) AS rank
FROM npc_memories_fts f
JOIN npc_memories m ON m.id = f.rowid
WHERE f.npc_id = ? AND npc_memories_fts MATCH ?
ORDER BY rank ASC
LIMIT 20`, npcID, ftsQ)
		if err == nil {
			for rows.Next() {
				var m MemoryItem
				var bm float64
				if rows.Scan(&m.ID, &m.NPCID, &m.SubjectType, &m.SubjectID, &m.Content, &m.Importance, &m.Valence, &m.Source, &m.DecayScore, &m.CreatedAt, &m.LastRecalledAt, &bm) == nil {
					m.Score += math.Max(0, 1.0/(1.0+math.Abs(bm))) * 0.45
					candidates[m.ID] = &m
				}
			}
			rows.Close()
		}
	}

	// 2. Recent + high-importance memories vector scan (bounded to last 80 rows for deterministic speed)
	qVec := decodeVec(encodeTrigramVec(query))
	rows, err := s.db.Query(`SELECT id,npc_id,subject_type,subject_id,content,importance,valence,source,embedding_blob,decay_score,created_at,last_recalled_at FROM npc_memories WHERE npc_id=? ORDER BY created_at DESC LIMIT 80`, npcID)
	if err != nil {
		return nil, err
	}
	now := float64(time.Now().Unix())
	for rows.Next() {
		var m MemoryItem
		var blob []byte
		if rows.Scan(&m.ID, &m.NPCID, &m.SubjectType, &m.SubjectID, &m.Content, &m.Importance, &m.Valence, &m.Source, &blob, &m.DecayScore, &m.CreatedAt, &m.LastRecalledAt) != nil {
			continue
		}
		cos := cosineSimilarity(qVec, decodeVec(blob))
		ageHours := math.Max(0, (now-float64(m.CreatedAt))/3600.0)
		recency := math.Exp(-ageHours / 72.0)
		imp := float64(m.Importance) / 10.0

		if existing, ok := candidates[m.ID]; ok {
			existing.Score += cos*0.35 + recency*0.12 + imp*0.18
		} else {
			m.Score = cos*0.35 + recency*0.15 + imp*0.20
			candidates[m.ID] = &m
		}
	}
	rows.Close()

	list := make([]MemoryItem, 0, len(candidates))
	for _, m := range candidates {
		list = append(list, *m)
	}
	sort.Slice(list, func(i, j int) bool { return list[i].Score > list[j].Score })
	if len(list) > topK {
		list = list[:topK]
	}
	return list, nil
}

func (s *Store) AppendTurn(npcID, speaker, text, emotion, actionCmd string, latencyMs int64, provider string) error {
	now := time.Now().Unix()
	var convID int64
	err := s.db.QueryRow(`SELECT id FROM conversations WHERE npc_id=? ORDER BY last_turn_at DESC LIMIT 1`, npcID).Scan(&convID)
	if err == sql.ErrNoRows {
		res, err := s.db.Exec(`INSERT INTO conversations(npc_id,started_at,last_turn_at) VALUES(?,?,?)`, npcID, now, now)
		if err != nil {
			return err
		}
		convID, _ = res.LastInsertId()
	} else if err != nil {
		return err
	}
	_, err = s.db.Exec(`INSERT INTO conversation_turns(conversation_id,npc_id,speaker,text,emotion,action_cmd,latency_ms,provider_used,created_at) VALUES(?,?,?,?,?,?,?,?,?)`,
		convID, npcID, speaker, text, emotion, actionCmd, latencyMs, provider, now)
	if err != nil {
		return err
	}
	_, _ = s.db.Exec(`UPDATE conversations SET last_turn_at=? WHERE id=?`, now, convID)
	return nil
}

func (s *Store) RecentTurns(npcID string, limit int) ([]Turn, error) {
	if limit <= 0 {
		limit = 6
	}
	rows, err := s.db.Query(`SELECT id,speaker,text,emotion,action_cmd,latency_ms,provider_used,created_at FROM conversation_turns WHERE npc_id=? ORDER BY id DESC LIMIT ?`, npcID, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]Turn, 0)
	for rows.Next() {
		var t Turn
		if err := rows.Scan(&t.ID, &t.Speaker, &t.Text, &t.Emotion, &t.ActionCmd, &t.LatencyMs, &t.ProviderUsed, &t.CreatedAt); err != nil {
			return nil, err
		}
		out = append(out, t)
	}
	// Reverse to chronological order
	for i, j := 0, len(out)-1; i < j; i, j = i+1, j-1 {
		out[i], out[j] = out[j], out[i]
	}
	return out, rows.Err()
}

func (s *Store) ListVoices() ([]VoiceProfile, error) {
	rows, err := s.db.Query(`SELECT id,display_name,provider,provider_voice_id,style_prompt,gender,age_bracket,accent,clone_wav_dir,preview_wav_path,is_custom,created_at FROM voice_profiles ORDER BY is_custom DESC, provider ASC, display_name ASC`)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]VoiceProfile, 0)
	for rows.Next() {
		var v VoiceProfile
		var custom int
		if err := rows.Scan(&v.ID, &v.DisplayName, &v.Provider, &v.ProviderVoiceID, &v.StylePrompt, &v.Gender, &v.AgeBracket, &v.Accent, &v.CloneWavDir, &v.PreviewWavPath, &custom, &v.CreatedAt); err != nil {
			return nil, err
		}
		v.IsCustom = custom != 0
		out = append(out, v)
	}
	return out, rows.Err()
}

func (s *Store) GetVoice(id string) (VoiceProfile, error) {
	var v VoiceProfile
	var custom int
	err := s.db.QueryRow(`SELECT id,display_name,provider,provider_voice_id,style_prompt,gender,age_bracket,accent,clone_wav_dir,preview_wav_path,is_custom,created_at FROM voice_profiles WHERE id=?`, id).
		Scan(&v.ID, &v.DisplayName, &v.Provider, &v.ProviderVoiceID, &v.StylePrompt, &v.Gender, &v.AgeBracket, &v.Accent, &v.CloneWavDir, &v.PreviewWavPath, &custom, &v.CreatedAt)
	v.IsCustom = custom != 0
	return v, err
}

func (s *Store) UpsertVoice(v VoiceProfile) error {
	if v.CreatedAt == 0 {
		v.CreatedAt = time.Now().Unix()
	}
	if v.Accent == "" {
		v.Accent = "pt-BR"
	}
	_, err := s.db.Exec(`
INSERT INTO voice_profiles(id,display_name,provider,provider_voice_id,style_prompt,gender,age_bracket,accent,clone_wav_dir,preview_wav_path,is_custom,created_at)
VALUES(?,?,?,?,?,?,?,?,?,?,?,?)
ON CONFLICT(id) DO UPDATE SET
    display_name=excluded.display_name,
    provider=excluded.provider,
    provider_voice_id=excluded.provider_voice_id,
    style_prompt=excluded.style_prompt,
    gender=excluded.gender,
    age_bracket=excluded.age_bracket,
    accent=excluded.accent,
    clone_wav_dir=excluded.clone_wav_dir,
    preview_wav_path=CASE WHEN excluded.preview_wav_path != '' THEN excluded.preview_wav_path ELSE voice_profiles.preview_wav_path END,
    is_custom=excluded.is_custom
`, v.ID, v.DisplayName, v.Provider, v.ProviderVoiceID, v.StylePrompt, v.Gender, v.AgeBracket, v.Accent, v.CloneWavDir, v.PreviewWavPath, boolToInt(v.IsCustom), v.CreatedAt)
	return err
}

func (s *Store) DeleteVoice(id string) error {
	_, err := s.db.Exec(`DELETE FROM voice_profiles WHERE id=? AND is_custom=1`, id)
	return err
}

func (s *Store) AddWorldEvent(ev WorldEvent) (int64, error) {
	if ev.CreatedAt == 0 {
		ev.CreatedAt = time.Now().Unix()
	}
	res, err := s.db.Exec(`INSERT INTO world_events(event_type,zone,coords_json,summary,severity,witness_npc_ids_json,created_at) VALUES(?,?,?,?,?,?,?)`,
		ev.EventType, ev.Zone, ev.CoordsJSON, ev.Summary, ev.Severity, ev.WitnessJSON, ev.CreatedAt)
	if err != nil {
		return 0, err
	}
	return res.LastInsertId()
}

func (s *Store) CreateSocialPost(p SocialPost) (SocialPost, error) {
	if p.CreatedAt == 0 {
		p.CreatedAt = time.Now().Unix()
	}
	if p.HashtagsJSON == "" {
		p.HashtagsJSON = "[]"
	}
	res, err := s.db.Exec(`INSERT INTO social_posts(author_npc_id,author_name,handle,body,zone,hashtags_json,likes,player_liked,linked_event_id,created_at) VALUES(?,?,?,?,?,?,?,0,?,?)`,
		p.AuthorNPCID, p.AuthorName, p.Handle, p.Body, p.Zone, p.HashtagsJSON, p.Likes, p.LinkedEventID, p.CreatedAt)
	if err != nil {
		return p, err
	}
	p.ID, _ = res.LastInsertId()
	return p, nil
}

func (s *Store) ListSocialPosts(limit int) ([]SocialPost, error) {
	if limit <= 0 {
		limit = 40
	}
	rows, err := s.db.Query(`SELECT id,author_npc_id,author_name,handle,body,zone,hashtags_json,likes,player_liked,linked_event_id,created_at FROM social_posts ORDER BY id DESC LIMIT ?`, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]SocialPost, 0)
	for rows.Next() {
		var p SocialPost
		var liked int
		if err := rows.Scan(&p.ID, &p.AuthorNPCID, &p.AuthorName, &p.Handle, &p.Body, &p.Zone, &p.HashtagsJSON, &p.Likes, &liked, &p.LinkedEventID, &p.CreatedAt); err != nil {
			return nil, err
		}
		p.PlayerLiked = liked != 0
		out = append(out, p)
	}
	rows.Close()
	for i := range out {
		crows, err := s.db.Query(`SELECT id,post_id,author_id,author_name,body,created_at FROM social_comments WHERE post_id=? ORDER BY id ASC LIMIT 20`, out[i].ID)
		if err == nil {
			for crows.Next() {
				var c SocialComment
				if crows.Scan(&c.ID, &c.PostID, &c.AuthorID, &c.AuthorName, &c.Body, &c.CreatedAt) == nil {
					out[i].Comments = append(out[i].Comments, c)
				}
			}
			crows.Close()
		}
	}
	return out, nil
}

func (s *Store) ToggleLikePost(postID int64) (SocialPost, error) {
	var liked int
	var authorID string
	err := s.db.QueryRow(`SELECT player_liked, author_npc_id FROM social_posts WHERE id=?`, postID).Scan(&liked, &authorID)
	if err != nil {
		return SocialPost{}, err
	}
	if liked == 0 {
		_, _ = s.db.Exec(`UPDATE social_posts SET likes=likes+1, player_liked=1 WHERE id=?`, postID)
		if authorID != "" {
			_ = s.AdjustRelationship(authorID, 2, 1, 0, 0, 1)
		}
	} else {
		_, _ = s.db.Exec(`UPDATE social_posts SET likes=MAX(0,likes-1), player_liked=0 WHERE id=?`, postID)
	}
	var p SocialPost
	var pl int
	err = s.db.QueryRow(`SELECT id,author_npc_id,author_name,handle,body,zone,hashtags_json,likes,player_liked,linked_event_id,created_at FROM social_posts WHERE id=?`, postID).
		Scan(&p.ID, &p.AuthorNPCID, &p.AuthorName, &p.Handle, &p.Body, &p.Zone, &p.HashtagsJSON, &p.Likes, &pl, &p.LinkedEventID, &p.CreatedAt)
	p.PlayerLiked = pl != 0
	return p, err
}

func (s *Store) AddSocialComment(postID int64, authorID, authorName, body string) (SocialComment, error) {
	now := time.Now().Unix()
	res, err := s.db.Exec(`INSERT INTO social_comments(post_id,author_id,author_name,body,created_at) VALUES(?,?,?,?,?)`, postID, authorID, authorName, body, now)
	if err != nil {
		return SocialComment{}, err
	}
	id, _ := res.LastInsertId()
	return SocialComment{ID: id, PostID: postID, AuthorID: authorID, AuthorName: authorName, Body: body, CreatedAt: now}, nil
}

func (s *Store) CreateNewsArticle(n NewsArticle) (NewsArticle, error) {
	if n.CreatedAt == 0 {
		n.CreatedAt = time.Now().Unix()
	}
	res, err := s.db.Exec(`INSERT INTO news_articles(headline,lead,body,severity,zone,linked_event_id,is_breaking,read_at,created_at) VALUES(?,?,?,?,?,?,?,0,?)`,
		n.Headline, n.Lead, n.Body, n.Severity, n.Zone, n.LinkedEventID, boolToInt(n.IsBreaking), n.CreatedAt)
	if err != nil {
		return n, err
	}
	n.ID, _ = res.LastInsertId()
	return n, nil
}

func (s *Store) ListNewsArticles(limit int) ([]NewsArticle, error) {
	if limit <= 0 {
		limit = 30
	}
	rows, err := s.db.Query(`SELECT id,headline,lead,body,severity,zone,linked_event_id,is_breaking,read_at,created_at FROM news_articles ORDER BY id DESC LIMIT ?`, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]NewsArticle, 0)
	for rows.Next() {
		var a NewsArticle
		var brk int
		if err := rows.Scan(&a.ID, &a.Headline, &a.Lead, &a.Body, &a.Severity, &a.Zone, &a.LinkedEventID, &brk, &a.ReadAt, &a.CreatedAt); err != nil {
			return nil, err
		}
		a.IsBreaking = brk != 0
		out = append(out, a)
	}
	return out, rows.Err()
}

func (s *Store) CreateGossipEvent(g GossipEvent) (GossipEvent, error) {
	if g.CreatedAt == 0 {
		g.CreatedAt = time.Now().Unix()
	}
	res, err := s.db.Exec(`INSERT INTO gossip_events(linked_event_id,origin_npc_id,origin_npc_name,topic,summary,severity,created_at) VALUES(?,?,?,?,?,?,?)`,
		g.LinkedEventID, g.OriginNPCID, g.OriginNPCName, g.Topic, g.Summary, g.Severity, g.CreatedAt)
	if err != nil {
		return g, err
	}
	g.ID, _ = res.LastInsertId()
	return g, nil
}

func (s *Store) AddGossipEdge(e GossipEdge) (GossipEdge, error) {
	if e.PropagatedAt == 0 {
		e.PropagatedAt = time.Now().Unix()
	}
	res, err := s.db.Exec(`INSERT INTO gossip_edges(gossip_id,source_npc_id,source_npc_name,target_npc_id,target_npc_name,hop_count,distorted_text,believability,propagated_at) VALUES(?,?,?,?,?,?,?,?,?)`,
		e.GossipID, e.SourceNPCID, e.SourceNPCName, e.TargetNPCID, e.TargetNPCName, e.HopCount, e.DistortedText, e.Believability, e.PropagatedAt)
	if err != nil {
		return e, err
	}
	e.ID, _ = res.LastInsertId()
	return e, nil
}

func (s *Store) ListGossipGraph(limit int) ([]GossipEvent, error) {
	if limit <= 0 {
		limit = 20
	}
	rows, err := s.db.Query(`SELECT id,linked_event_id,origin_npc_id,origin_npc_name,topic,summary,severity,created_at FROM gossip_events ORDER BY id DESC LIMIT ?`, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]GossipEvent, 0)
	for rows.Next() {
		var g GossipEvent
		if err := rows.Scan(&g.ID, &g.LinkedEventID, &g.OriginNPCID, &g.OriginNPCName, &g.Topic, &g.Summary, &g.Severity, &g.CreatedAt); err != nil {
			return nil, err
		}
		out = append(out, g)
	}
	rows.Close()
	for i := range out {
		erows, err := s.db.Query(`SELECT id,gossip_id,source_npc_id,source_npc_name,target_npc_id,target_npc_name,hop_count,distorted_text,believability,propagated_at FROM gossip_edges WHERE gossip_id=? ORDER BY id ASC`, out[i].ID)
		if err == nil {
			for erows.Next() {
				var e GossipEdge
				if erows.Scan(&e.ID, &e.GossipID, &e.SourceNPCID, &e.SourceNPCName, &e.TargetNPCID, &e.TargetNPCName, &e.HopCount, &e.DistortedText, &e.Believability, &e.PropagatedAt) == nil {
					out[i].Edges = append(out[i].Edges, e)
				}
			}
			erows.Close()
		}
	}
	return out, nil
}

func (s *Store) AddPhoneMessage(npcID, npcName, sender, body string) (PhoneMessage, error) {
	now := time.Now().Unix()
	res, err := s.db.Exec(`INSERT INTO phone_messages(npc_id,npc_name,sender,body,status,created_at) VALUES(?,?,?,?,'sent',?)`,
		npcID, npcName, sender, body, now)
	if err != nil {
		return PhoneMessage{}, err
	}
	id, _ := res.LastInsertId()
	return PhoneMessage{ID: id, NPCID: npcID, NPCName: npcName, Sender: sender, Body: body, Status: "sent", CreatedAt: now}, nil
}

func (s *Store) ListPhoneMessages(npcID string, limit int) ([]PhoneMessage, error) {
	if limit <= 0 {
		limit = 50
	}
	var rows *sql.Rows
	var err error
	if npcID != "" {
		rows, err = s.db.Query(`SELECT id,npc_id,npc_name,sender,body,status,created_at FROM phone_messages WHERE npc_id=? ORDER BY id DESC LIMIT ?`, npcID, limit)
	} else {
		rows, err = s.db.Query(`SELECT id,npc_id,npc_name,sender,body,status,created_at FROM phone_messages ORDER BY id DESC LIMIT ?`, limit)
	}
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := make([]PhoneMessage, 0)
	for rows.Next() {
		var m PhoneMessage
		if err := rows.Scan(&m.ID, &m.NPCID, &m.NPCName, &m.Sender, &m.Body, &m.Status, &m.CreatedAt); err != nil {
			return nil, err
		}
		out = append(out, m)
	}
	for i, j := 0, len(out)-1; i < j; i, j = i+1, j-1 {
		out[i], out[j] = out[j], out[i]
	}
	return out, rows.Err()
}

func (s *Store) SaveSetting(key string, val any) error {
	b, err := json.Marshal(val)
	if err != nil {
		return err
	}
	_, err = s.db.Exec(`INSERT INTO settings(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value`, key, string(b))
	return err
}

func (s *Store) LoadSetting(key string, dst any) (bool, error) {
	var raw string
	err := s.db.QueryRow(`SELECT value FROM settings WHERE key=?`, key).Scan(&raw)
	if err == sql.ErrNoRows {
		return false, nil
	}
	if err != nil {
		return false, err
	}
	return true, json.Unmarshal([]byte(raw), dst)
}

// Helpers for compact local trigram vectors (64 float32 dims = 256 bytes per memory)
const vecDims = 64

func encodeTrigramVec(text string) []byte {
	s := strings.ToLower(strings.TrimSpace(text))
	var v [vecDims]float32
	runes := []rune(s)
	if len(runes) < 3 {
		for _, r := range runes {
			v[int(r)%vecDims] += 1.0
		}
	} else {
		for i := 0; i <= len(runes)-3; i++ {
			h := uint32(2166136261)
			for j := 0; j < 3; j++ {
				h ^= uint32(runes[i+j])
				h *= 16777619
			}
			v[h%vecDims] += 1.0
		}
	}
	var norm float64
	for _, x := range v {
		norm += float64(x * x)
	}
	norm = math.Sqrt(norm)
	buf := make([]byte, vecDims*4)
	for i, x := range v {
		val := float32(0)
		if norm > 0 {
			val = float32(float64(x) / norm)
		}
		binary.LittleEndian.PutUint32(buf[i*4:(i+1)*4], math.Float32bits(val))
	}
	return buf
}

func decodeVec(b []byte) [vecDims]float32 {
	var v [vecDims]float32
	if len(b) < vecDims*4 {
		return v
	}
	for i := 0; i < vecDims; i++ {
		v[i] = math.Float32frombits(binary.LittleEndian.Uint32(b[i*4 : (i+1)*4]))
	}
	return v
}

func cosineSimilarity(a, b [vecDims]float32) float64 {
	var dot float64
	for i := 0; i < vecDims; i++ {
		dot += float64(a[i] * b[i])
	}
	if dot < 0 {
		return 0
	}
	return dot
}

func sanitizeFTSQuery(q string) string {
	fields := strings.Fields(strings.ToLower(q))
	clean := make([]string, 0, len(fields))
	for _, f := range fields {
		var sb strings.Builder
		for _, r := range f {
			if (r >= 'a' && r <= 'z') || (r >= '0' && r <= '9') || r >= 0x00C0 {
				sb.WriteRune(r)
			}
		}
		tok := sb.String()
		if len(tok) >= 2 {
			clean = append(clean, fmt.Sprintf(`"%s"*`, tok))
		}
	}
	if len(clean) == 0 {
		return ""
	}
	return strings.Join(clean, " OR ")
}

func clamp(v, lo, hi float64) float64 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

func boolToInt(b bool) int {
	if b {
		return 1
	}
	return 0
}
