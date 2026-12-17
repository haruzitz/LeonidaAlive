package memory

import (
	"database/sql"
	"fmt"
	"os"
	"path/filepath"
	"time"

	_ "modernc.org/sqlite"
)

// OpenDB opens (or creates) the SQLite database in WAL mode with FTS5 enabled and runs migrations.
func OpenDB(dbPath string) (*sql.DB, error) {
	if dbPath != ":memory:" {
		if err := os.MkdirAll(filepath.Dir(dbPath), 0o755); err != nil {
			return nil, fmt.Errorf("create db dir: %w", err)
		}
	}
	db, err := sql.Open("sqlite", dbPath)
	if err != nil {
		return nil, fmt.Errorf("open sqlite: %w", err)
	}
	// Single writer pool prevents SQLITE_BUSY under concurrent goroutines in Go.
	db.SetMaxOpenConns(1)

	pragmas := []string{
		"PRAGMA journal_mode=WAL;",
		"PRAGMA synchronous=NORMAL;",
		"PRAGMA busy_timeout=5000;",
		"PRAGMA foreign_keys=ON;",
	}
	for _, p := range pragmas {
		if _, err := db.Exec(p); err != nil {
			_ = db.Close()
			return nil, fmt.Errorf("exec %q: %w", p, err)
		}
	}
	if err := migrate(db); err != nil {
		_ = db.Close()
		return nil, err
	}
	if err := seedDefaults(db); err != nil {
		_ = db.Close()
		return nil, err
	}
	return db, nil
}

func migrate(db *sql.DB) error {
	schema := `
CREATE TABLE IF NOT EXISTS voice_profiles (
    id TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    provider TEXT NOT NULL,
    provider_voice_id TEXT NOT NULL,
    style_prompt TEXT NOT NULL DEFAULT '',
    gender TEXT NOT NULL DEFAULT 'any',
    age_bracket TEXT NOT NULL DEFAULT 'adult',
    accent TEXT NOT NULL DEFAULT 'pt-BR',
    clone_wav_dir TEXT NOT NULL DEFAULT '',
    preview_wav_path TEXT NOT NULL DEFAULT '',
    is_custom INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS npcs (
    id TEXT PRIMARY KEY,
    signature_hash TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL,
    gender TEXT NOT NULL DEFAULT 'unknown',
    age_bracket TEXT NOT NULL DEFAULT 'adult',
    accent_region TEXT NOT NULL DEFAULT 'Leonida PT-BR',
    occupation TEXT NOT NULL DEFAULT 'Morador',
    bio TEXT NOT NULL DEFAULT '',
    traits_json TEXT NOT NULL DEFAULT '[]',
    routine_json TEXT NOT NULL DEFAULT '{}',
    voice_profile_id TEXT NOT NULL DEFAULT '',
    current_mood TEXT NOT NULL DEFAULT 'neutro',
    current_thought TEXT NOT NULL DEFAULT '',
    last_zone TEXT NOT NULL DEFAULT 'Vice Beach',
    last_coords_json TEXT NOT NULL DEFAULT '{"x":0,"y":0,"z":0}',
    is_pinned INTEGER NOT NULL DEFAULT 0,
    first_met_at INTEGER NOT NULL,
    last_seen_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS npc_memories (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    npc_id TEXT NOT NULL,
    subject_type TEXT NOT NULL DEFAULT 'player',
    subject_id TEXT NOT NULL DEFAULT 'player',
    content TEXT NOT NULL,
    importance INTEGER NOT NULL DEFAULT 5,
    valence REAL NOT NULL DEFAULT 0.0,
    source TEXT NOT NULL DEFAULT 'direct',
    embedding_blob BLOB,
    decay_score REAL NOT NULL DEFAULT 1.0,
    created_at INTEGER NOT NULL,
    last_recalled_at INTEGER NOT NULL,
    FOREIGN KEY(npc_id) REFERENCES npcs(id) ON DELETE CASCADE
);

CREATE VIRTUAL TABLE IF NOT EXISTS npc_memories_fts USING fts5(
    content,
    npc_id UNINDEXED,
    content='npc_memories',
    content_rowid='id',
    tokenize='unicode61 remove_diacritics 1'
);

CREATE TRIGGER IF NOT EXISTS npc_memories_ai AFTER INSERT ON npc_memories BEGIN
    INSERT INTO npc_memories_fts(rowid, content, npc_id) VALUES (new.id, new.content, new.npc_id);
END;
CREATE TRIGGER IF NOT EXISTS npc_memories_ad AFTER DELETE ON npc_memories BEGIN
    INSERT INTO npc_memories_fts(npc_memories_fts, rowid, content, npc_id) VALUES('delete', old.id, old.content, old.npc_id);
END;
CREATE TRIGGER IF NOT EXISTS npc_memories_au AFTER UPDATE ON npc_memories BEGIN
    INSERT INTO npc_memories_fts(npc_memories_fts, rowid, content, npc_id) VALUES('delete', old.id, old.content, old.npc_id);
    INSERT INTO npc_memories_fts(rowid, content, npc_id) VALUES (new.id, new.content, new.npc_id);
END;

CREATE TABLE IF NOT EXISTS relationships (
    entity_a TEXT NOT NULL,
    entity_b TEXT NOT NULL,
    friendship REAL NOT NULL DEFAULT 0,
    trust REAL NOT NULL DEFAULT 0,
    fear REAL NOT NULL DEFAULT 0,
    romance REAL NOT NULL DEFAULT 0,
    familiarity REAL NOT NULL DEFAULT 0,
    status_label TEXT NOT NULL DEFAULT 'Desconhecido',
    updated_at INTEGER NOT NULL,
    PRIMARY KEY(entity_a, entity_b)
);

CREATE TABLE IF NOT EXISTS conversations (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    npc_id TEXT NOT NULL,
    started_at INTEGER NOT NULL,
    last_turn_at INTEGER NOT NULL,
    summary TEXT NOT NULL DEFAULT '',
    FOREIGN KEY(npc_id) REFERENCES npcs(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS conversation_turns (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    conversation_id INTEGER NOT NULL,
    npc_id TEXT NOT NULL,
    speaker TEXT NOT NULL,
    text TEXT NOT NULL,
    emotion TEXT NOT NULL DEFAULT 'neutro',
    action_cmd TEXT NOT NULL DEFAULT 'nenhuma',
    latency_ms INTEGER NOT NULL DEFAULT 0,
    provider_used TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    FOREIGN KEY(conversation_id) REFERENCES conversations(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS world_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    event_type TEXT NOT NULL,
    zone TEXT NOT NULL,
    coords_json TEXT NOT NULL DEFAULT '{"x":0,"y":0,"z":0}',
    summary TEXT NOT NULL,
    severity INTEGER NOT NULL DEFAULT 1,
    witness_npc_ids_json TEXT NOT NULL DEFAULT '[]',
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS gossip_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    linked_event_id INTEGER,
    origin_npc_id TEXT NOT NULL,
    origin_npc_name TEXT NOT NULL DEFAULT '',
    topic TEXT NOT NULL,
    summary TEXT NOT NULL,
    severity INTEGER NOT NULL DEFAULT 1,
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS gossip_edges (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    gossip_id INTEGER NOT NULL,
    source_npc_id TEXT NOT NULL,
    source_npc_name TEXT NOT NULL DEFAULT '',
    target_npc_id TEXT NOT NULL,
    target_npc_name TEXT NOT NULL DEFAULT '',
    hop_count INTEGER NOT NULL DEFAULT 1,
    distorted_text TEXT NOT NULL,
    believability REAL NOT NULL DEFAULT 0.85,
    propagated_at INTEGER NOT NULL,
    FOREIGN KEY(gossip_id) REFERENCES gossip_events(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS social_posts (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    author_npc_id TEXT NOT NULL,
    author_name TEXT NOT NULL,
    handle TEXT NOT NULL,
    body TEXT NOT NULL,
    zone TEXT NOT NULL DEFAULT 'Vice City',
    hashtags_json TEXT NOT NULL DEFAULT '[]',
    likes INTEGER NOT NULL DEFAULT 0,
    player_liked INTEGER NOT NULL DEFAULT 0,
    linked_event_id INTEGER DEFAULT 0,
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS social_comments (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    post_id INTEGER NOT NULL,
    author_id TEXT NOT NULL,
    author_name TEXT NOT NULL,
    body TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    FOREIGN KEY(post_id) REFERENCES social_posts(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS news_articles (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    headline TEXT NOT NULL,
    lead TEXT NOT NULL,
    body TEXT NOT NULL,
    severity INTEGER NOT NULL DEFAULT 1,
    zone TEXT NOT NULL DEFAULT 'Leonida',
    linked_event_id INTEGER DEFAULT 0,
    is_breaking INTEGER NOT NULL DEFAULT 0,
    read_at INTEGER DEFAULT 0,
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS phone_messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    npc_id TEXT NOT NULL,
    npc_name TEXT NOT NULL DEFAULT '',
    sender TEXT NOT NULL,
    body TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'sent',
    created_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS api_providers (
    id TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    kind TEXT NOT NULL,
    base_url TEXT NOT NULL,
    default_model TEXT NOT NULL,
    requires_key INTEGER NOT NULL DEFAULT 1,
    enabled INTEGER NOT NULL DEFAULT 1,
    priority INTEGER NOT NULL DEFAULT 10
);

CREATE TABLE IF NOT EXISTS api_keys (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    provider_id TEXT NOT NULL,
    label TEXT NOT NULL,
    encrypted_key TEXT NOT NULL,
    masked_key TEXT NOT NULL,
    fingerprint TEXT NOT NULL,
    enabled INTEGER NOT NULL DEFAULT 1,
    status TEXT NOT NULL DEFAULT 'HEALTHY',
    cooldown_until INTEGER NOT NULL DEFAULT 0,
    last_error TEXT NOT NULL DEFAULT '',
    last_latency_ms INTEGER NOT NULL DEFAULT 0,
    success_count INTEGER NOT NULL DEFAULT 0,
    error_count INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL,
    FOREIGN KEY(provider_id) REFERENCES api_providers(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS role_routing (
    role TEXT PRIMARY KEY,
    primary_provider TEXT NOT NULL,
    primary_model TEXT NOT NULL,
    fallback_provider TEXT NOT NULL,
    fallback_model TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
`
	if _, err := db.Exec(schema); err != nil {
		return fmt.Errorf("run schema migration: %w", err)
	}
	return nil
}

func seedDefaults(db *sql.DB) error {
	now := time.Now().Unix()

	providers := []struct {
		id, name, kind, url, model string
		reqKey, defEnabled, prio   int
	}{
		{"gemini", "Google AI Studio (Gemini)", "llm_tts", "https://generativelanguage.googleapis.com/v1beta", "gemini-3.1-flash-lite", 1, 1, 1},
		{"groq", "Groq Cloud", "llm_stt", "https://api.groq.com/openai/v1", "openai/gpt-oss-20b", 1, 1, 2},
		{"openrouter", "OpenRouter", "llm", "https://openrouter.ai/api/v1", "google/gemini-3.1-flash-lite", 1, 1, 3},
		{"deepseek", "DeepSeek", "llm", "https://api.deepseek.com/v1", "deepseek-chat", 1, 1, 4},
		{"nvidia_nim", "NVIDIA NIM", "llm", "https://integrate.api.nvidia.com/v1", "qwen/qwen3.8-27b", 1, 1, 5},
		{"openai", "OpenAI", "llm_stt_tts", "https://api.openai.com/v1", "gpt-4.1-mini", 1, 1, 6},
		{"ollama", "Ollama (Local)", "llm", "http://127.0.0.1:11434/v1", "qwen3:8b", 0, 0, 20},
		{"lmstudio", "LM Studio (Local)", "llm", "http://127.0.0.1:1234/v1", "local-model", 0, 0, 21},
		{"llamacpp", "llama.cpp Server (Local)", "llm", "http://127.0.0.1:8080/v1", "local-model", 0, 0, 22},
		{"custom_openai", "Custom OpenAI-Compatible", "llm", "http://127.0.0.1:8000/v1", "custom-model", 0, 0, 30},
		{"elevenlabs", "ElevenLabs TTS", "tts", "https://api.elevenlabs.io/v1", "eleven_multilingual_v2", 1, 1, 2},
		{"inworld", "Inworld AI TTS", "tts", "https://api.inworld.ai/tts/v1", "inworld-tts-1", 1, 1, 3},
		{"kokoro", "Kokoro-FastAPI (Open-Source)", "tts", "http://127.0.0.1:8880/v1", "kokoro", 0, 0, 10},
		{"chatterbox", "Chatterbox TTS API (Clone Open-Source)", "tts", "http://127.0.0.1:4123/v1", "chatterbox", 0, 0, 11},
		{"qwen3_tts", "Qwen3-TTS Server (Clone Open-Source)", "tts", "http://127.0.0.1:8890/v1", "qwen3-tts", 0, 0, 12},
		{"f5_tts", "F5-TTS API (Clone Open-Source)", "tts", "http://127.0.0.1:7860/v1", "f5-tts", 0, 0, 13},
		{"orpheus_tts", "Orpheus-TTS API (Open-Source)", "tts", "http://127.0.0.1:5005/v1", "orpheus", 0, 0, 14},
		{"pocket_tts", "PocketTTS (CPU Ultraleve)", "tts", "http://127.0.0.1:8895/v1", "pocket-tts", 0, 0, 15},
		{"piper", "Piper TTS (Local ONNX)", "tts", "http://127.0.0.1:5000", "pt_BR-faber-medium", 0, 0, 16},
		{"edge_tts", "Edge Neural TTS (PT-BR Sem Chave)", "tts", "wss://api.msedgeservices.com/tts/cognitiveservices/websocket/v1", "pt-BR-AntonioNeural", 0, 1, 99},
		{"whisper_cpp", "whisper.cpp Server (STT Local)", "stt", "http://127.0.0.1:8178", "large-v3-turbo", 0, 0, 10},
	}
	for _, p := range providers {
		if _, err := db.Exec(`INSERT OR IGNORE INTO api_providers(id,display_name,kind,base_url,default_model,requires_key,enabled,priority) VALUES(?,?,?,?,?,?,?,?)`,
			p.id, p.name, p.kind, p.url, p.model, p.reqKey, p.defEnabled, p.prio); err != nil {
			return err
		}
	}

	routes := []struct{ role, pProv, pMod, fProv, fMod string }{
		{"stt", "groq", "whisper-large-v3-turbo", "openai", "whisper-1"},
		{"fast_router", "gemini", "gemini-3.1-flash-lite", "openrouter", "google/gemini-3.1-flash-lite"},
		{"ambient_chatter", "gemini", "gemini-3.1-flash-lite", "openrouter", "google/gemini-3.1-flash-lite"},
		{"main_dialogue", "gemini", "gemini-3.1-flash-lite", "groq", "qwen/qwen3.8-27b"},
		{"memory_summarizer", "gemini", "gemini-3.1-flash-lite", "groq", "openai/gpt-oss-20b"},
		{"world_social_news", "gemini", "gemini-3.1-flash-lite", "openrouter", "google/gemini-3.1-flash-lite"},
		{"tts_primary", "gemini", "gemini-3.8-flash-tts", "edge_tts", "pt-BR-AntonioNeural"},
		{"tts_fallback", "gemini", "gemini-2.5-flash-preview-tts", "edge_tts", "pt-BR-AntonioNeural"},
	}
	for _, r := range routes {
		if _, err := db.Exec(`INSERT OR IGNORE INTO role_routing(role,primary_provider,primary_model,fallback_provider,fallback_model) VALUES(?,?,?,?,?)`,
			r.role, r.pProv, r.pMod, r.fProv, r.fMod); err != nil {
			return err
		}
	}

	// Clean migration of retired 2025 model IDs in existing v1.0.0 databases
	legacyMigrations := []string{
		`UPDATE api_providers SET default_model='gemini-3.1-flash-lite' WHERE id='gemini' AND default_model IN ('gemini-2.5-flash','gemini-2.5-flash-lite');`,
		`UPDATE api_providers SET default_model='openai/gpt-oss-20b' WHERE id='groq' AND default_model IN ('llama-3.3-70b-versatile','llama-3.1-8b-instant');`,
		`UPDATE role_routing SET primary_model='gemini-3.1-flash-lite' WHERE primary_provider='gemini' AND primary_model IN ('gemini-2.5-flash','gemini-2.5-flash-lite');`,
		`UPDATE role_routing SET fallback_model='gemini-3.1-flash-lite' WHERE fallback_provider='gemini' AND fallback_model IN ('gemini-2.5-flash','gemini-2.5-flash-lite');`,
		`UPDATE role_routing SET primary_model='gemini-3.8-flash-tts' WHERE role='tts_primary' AND primary_provider='gemini' AND primary_model='gemini-2.5-flash-preview-tts';`,
		`UPDATE role_routing SET primary_model='openai/gpt-oss-20b' WHERE primary_provider='groq' AND primary_model='llama-3.1-8b-instant';`,
		`UPDATE role_routing SET fallback_model='openai/gpt-oss-20b' WHERE fallback_provider='groq' AND fallback_model='llama-3.1-8b-instant';`,
		`UPDATE role_routing SET primary_model='qwen/qwen3.8-27b' WHERE primary_provider='groq' AND primary_model='llama-3.3-70b-versatile';`,
		`UPDATE role_routing SET fallback_model='qwen/qwen3.8-27b' WHERE fallback_provider='groq' AND fallback_model='llama-3.3-70b-versatile';`,
	}
	for _, q := range legacyMigrations {
		_, _ = db.Exec(q)
	}

	// One-time v1.2.0 migration for existing v1.0/v1.1 user databases:
	// - Disable unconfigured offline local providers that caused mute NPCs (kokoro, piper, etc.)
	// - Clear offline voice assignments on existing NPCs so VoiceManager reassigns active gender-matched voices
	// - Prefer Gemini/OpenRouter for fast_router and reset old Groq reasoning-guard cooldowns
	var migV120 string
	if err := db.QueryRow(`SELECT value FROM settings WHERE key='migration_v120'`).Scan(&migV120); err != nil {
		v120Queries := []string{
			`UPDATE api_providers SET enabled=0 WHERE id IN ('ollama','lmstudio','llamacpp','custom_openai','kokoro','chatterbox','qwen3_tts','f5_tts','orpheus_tts','pocket_tts','piper','whisper_cpp');`,
			`UPDATE role_routing SET primary_provider='gemini', primary_model='gemini-3.1-flash-lite', fallback_provider='openrouter', fallback_model='google/gemini-3.1-flash-lite' WHERE role='fast_router' AND primary_provider='groq';`,
			`UPDATE role_routing SET primary_provider='gemini', primary_model='gemini-2.5-flash-preview-tts', fallback_provider='edge_tts', fallback_model='pt-BR-AntonioNeural' WHERE role='tts_fallback' AND fallback_provider='kokoro';`,
			`UPDATE npcs SET voice_profile_id='' WHERE voice_profile_id LIKE 'kokoro%' OR voice_profile_id LIKE 'piper%' OR voice_profile_id LIKE 'chatterbox%' OR voice_profile_id LIKE 'qwen3%' OR voice_profile_id LIKE 'f5_%' OR voice_profile_id LIKE 'orpheus%' OR voice_profile_id LIKE 'pocket%';`,
			`UPDATE api_keys SET status='HEALTHY', cooldown_until=0, last_error='' WHERE provider_id='groq' AND last_error LIKE '%reasoning guard%';`,
			`INSERT OR REPLACE INTO settings(key,value) VALUES('migration_v120','1');`,
		}
		for _, q := range v120Queries {
			_, _ = db.Exec(q)
		}
	}

	// v1.3.0 migration: update Edge Neural TTS endpoint to api.msedgeservices.com (2026) and clear stale edge cooldowns
	var migV130 string
	if err := db.QueryRow(`SELECT value FROM settings WHERE key='migration_v130'`).Scan(&migV130); err != nil {
		v130Queries := []string{
			`UPDATE api_providers SET base_url='wss://api.msedgeservices.com/tts/cognitiveservices/websocket/v1', enabled=1 WHERE id='edge_tts';`,
			`INSERT OR REPLACE INTO settings(key,value) VALUES('migration_v130','1');`,
		}
		for _, q := range v130Queries {
			_, _ = db.Exec(q)
		}
	}

	// Neural/Cloud/Open-source PT-BR voices ONLY (zero Windows SAPI!)
	voices := []struct {
		id, name, prov, vid, style, gender, age, accent string
	}{
		{"edge_antonio", "Antonio Neural (PT-BR Masculino Firme)", "edge_tts", "pt-BR-AntonioNeural", "natural, firme, brasileiro", "male", "adult", "pt-BR"},
		{"edge_francisca", "Francisca Neural (PT-BR Feminina Expressiva)", "edge_tts", "pt-BR-FranciscaNeural", "calorosa, natural, brasileira", "female", "adult", "pt-BR"},
		{"edge_thalita", "Thalita Multilíngue (PT-BR Jovem)", "edge_tts", "pt-BR-ThalitaMultilingualNeural", "jovem, ágil, Vice Beach", "female", "young", "pt-BR"},
		{"edge_fabio", "Fabio Neural (PT-BR Descontraído)", "edge_tts", "pt-BR-FabioNeural", "descontraído, rua, carioca/leonida", "male", "young", "pt-BR"},
		{"edge_donato", "Donato Neural (PT-BR Maduro)", "edge_tts", "pt-BR-DonatoNeural", "grave, maduro, experiente", "male", "senior", "pt-BR"},
		{"edge_giovanna", "Giovanna Neural (PT-BR Urbana)", "edge_tts", "pt-BR-GiovannaNeural", "direta, urbana, confiante", "female", "young", "pt-BR"},
		{"gemini_zephyr", "Gemini Zephyr (PT-BR Jovem Animada)", "gemini", "Zephyr", "Fale em português do Brasil natural, ritmo animado de praia em Vice City.", "female", "young", "pt-BR"},
		{"gemini_puck", "Gemini Puck (PT-BR Malandro Rápido)", "gemini", "Puck", "Fale em português do Brasil coloquial e rápido, tom esperto de rua.", "male", "young", "pt-BR"},
		{"gemini_charon", "Gemini Charon (PT-BR Grave Sério)", "gemini", "Charon", "Fale em português do Brasil com voz grave, firme e realista.", "male", "adult", "pt-BR"},
		{"gemini_kore", "Gemini Kore (PT-BR Firme Segura)", "gemini", "Kore", "Fale em português do Brasil claro, confiante e expressivo.", "female", "adult", "pt-BR"},
		{"gemini_aoede", "Gemini Aoede (PT-BR Calorosa Natural)", "gemini", "Aoede", "Fale em português do Brasil caloroso, espontâneo e expressivo.", "female", "adult", "pt-BR"},
		{"gemini_fenrir", "Gemini Fenrir (PT-BR Intenso)", "gemini", "Fenrir", "Fale em português do Brasil intenso, direto e emocional.", "male", "adult", "pt-BR"},
		{"kokoro_alex", "Kokoro PM Alex (PT-BR Open-Source)", "kokoro", "pm_alex", "natural pt-br", "male", "adult", "pt-BR"},
		{"kokoro_dora", "Kokoro PF Dora (PT-BR Open-Source)", "kokoro", "pf_dora", "natural pt-br", "female", "adult", "pt-BR"},
		{"piper_faber", "Piper Faber (PT-BR Local ONNX)", "piper", "pt_BR-faber-medium", "local offline", "male", "adult", "pt-BR"},
	}
	for _, v := range voices {
		if _, err := db.Exec(`INSERT OR IGNORE INTO voice_profiles(id,display_name,provider,provider_voice_id,style_prompt,gender,age_bracket,accent,is_custom,created_at) VALUES(?,?,?,?,?,?,?,?,0,?)`,
			v.id, v.name, v.prov, v.vid, v.style, v.gender, v.age, v.accent, now); err != nil {
			return err
		}
	}

	// Seed 2 starter living contacts so the phone/dashboard has rich initial state out of the box
	starterNPCs := []struct {
		id, sig, name, gender, age, occ, bio, voice, mood, thought, zone string
	}{
		{"npc_mateus_silva", "seed_mateus_01", "Mateus 'Dumbo' Silva", "male", "young", "Mecânico na Oficina Ocean View", "Cresceu mexendo em motores preparados em Ocean Beach. Conhece todo mundo do submundo automotivo.", "edge_fabio", "alegre", "Preciso terminar aquele turbo antes da meia-noite...", "Ocean Beach"},
		{"npc_camila_rocha", "seed_camila_02", "Camila Rocha", "female", "young", "Repórter Freelancer do Leonida News", "Fica sempre de olho nos rádios da polícia e publica furos no LeonidaGram antes da TV.", "edge_thalita", "curiosa", "Ouvi sirenes perto de Wynwood, será que tem matéria aí?", "Wynwood"},
	}
	for _, n := range starterNPCs {
		if _, err := db.Exec(`INSERT OR IGNORE INTO npcs(id,signature_hash,name,gender,age_bracket,accent_region,occupation,bio,traits_json,routine_json,voice_profile_id,current_mood,current_thought,last_zone,is_pinned,first_met_at,last_seen_at) VALUES(?,?,?,?,?,'Leonida PT-BR',?,?, '["observador","comunicativo"]', '{"morning":"Trabalho","afternoon":"Rua","night":"Lazer"}', ?, ?, ?, ?, 1, ?, ?)`,
			n.id, n.sig, n.name, n.gender, n.age, n.occ, n.bio, n.voice, n.mood, n.thought, n.zone, now, now); err != nil {
			return err
		}
		_, _ = db.Exec(`INSERT OR IGNORE INTO relationships(entity_a,entity_b,friendship,trust,fear,romance,familiarity,status_label,updated_at) VALUES('player',?,15,10,0,0,20,'Conhecido',?)`, n.id, now)
	}

	return nil
}
