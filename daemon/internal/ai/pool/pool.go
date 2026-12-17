package pool

import (
	"database/sql"
	"errors"
	"fmt"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/haruzitz/leonida-alive/daemon/internal/crypto"
)

type KeyStatus string

const (
	StatusHealthy  KeyStatus = "HEALTHY"
	StatusCooldown KeyStatus = "COOLDOWN"
	StatusDegraded KeyStatus = "DEGRADED"
	StatusInvalid  KeyStatus = "INVALID"
)

type ProviderInfo struct {
	ID           string `json:"id"`
	DisplayName  string `json:"display_name"`
	Kind         string `json:"kind"`
	BaseURL      string `json:"base_url"`
	DefaultModel string `json:"default_model"`
	RequiresKey  bool   `json:"requires_key"`
	Enabled      bool   `json:"enabled"`
	Priority     int    `json:"priority"`
}

type KeyEntry struct {
	ID            int64     `json:"id"`
	ProviderID    string    `json:"provider_id"`
	Label         string    `json:"label"`
	MaskedKey     string    `json:"masked_key"`
	Enabled       bool      `json:"enabled"`
	Status        KeyStatus `json:"status"`
	CooldownUntil int64     `json:"cooldown_until"`
	CooldownLeftS int64     `json:"cooldown_left_s"`
	LastError     string    `json:"last_error"`
	LastLatencyMs int64     `json:"last_latency_ms"`
	SuccessCount  int64     `json:"success_count"`
	ErrorCount    int64     `json:"error_count"`
	plaintext     string
}

type RoleRoute struct {
	Role             string `json:"role"`
	PrimaryProvider  string `json:"primary_provider"`
	PrimaryModel     string `json:"primary_model"`
	FallbackProvider string `json:"fallback_provider"`
	FallbackModel    string `json:"fallback_model"`
}

type RouteCandidate struct {
	Provider   ProviderInfo
	Model      string
	KeyID      int64
	PlainKey   string
	KeyLabel   string
	CompactDoc bool
}

type localHealthEntry struct {
	ok        bool
	checkedAt time.Time
}

// Pool manages multi-provider API keys, cooldowns, round-robin balancing, and ambient token budgets.
type Pool struct {
	mu           sync.Mutex
	db           *sql.DB
	providers    map[string]ProviderInfo
	keys         map[string][]*KeyEntry // providerID -> keys
	rrIndex      map[string]int
	routes       map[string]RoleRoute
	ambientQuota float64
	lastRefill   time.Time
	density      int // 0..100

	healthMu    sync.Mutex
	localHealth map[string]localHealthEntry
}

func NewPool(db *sql.DB) (*Pool, error) {
	p := &Pool{
		db:           db,
		providers:    make(map[string]ProviderInfo),
		keys:         make(map[string][]*KeyEntry),
		rrIndex:      make(map[string]int),
		routes:       make(map[string]RoleRoute),
		ambientQuota: 0.0,
		lastRefill:   time.Now(),
		density:      45,
		localHealth:  make(map[string]localHealthEntry),
	}
	if err := p.Reload(); err != nil {
		return nil, err
	}
	return p, nil
}

func (p *Pool) Reload() error {
	p.mu.Lock()
	defer p.mu.Unlock()

	p.providers = make(map[string]ProviderInfo)
	p.keys = make(map[string][]*KeyEntry)
	p.routes = make(map[string]RoleRoute)

	prows, err := p.db.Query(`SELECT id,display_name,kind,base_url,default_model,requires_key,enabled,priority FROM api_providers ORDER BY priority ASC`)
	if err != nil {
		return err
	}
	for prows.Next() {
		var pr ProviderInfo
		var req, en int
		if prows.Scan(&pr.ID, &pr.DisplayName, &pr.Kind, &pr.BaseURL, &pr.DefaultModel, &req, &en, &pr.Priority) == nil {
			pr.RequiresKey = req != 0
			pr.Enabled = en != 0
			p.providers[pr.ID] = pr
		}
	}
	prows.Close()

	krows, err := p.db.Query(`SELECT id,provider_id,label,encrypted_key,masked_key,enabled,status,cooldown_until,last_error,last_latency_ms,success_count,error_count FROM api_keys ORDER BY id ASC`)
	if err != nil {
		return err
	}
	for krows.Next() {
		var k KeyEntry
		var enc string
		var en int
		var st string
		if krows.Scan(&k.ID, &k.ProviderID, &k.Label, &enc, &k.MaskedKey, &en, &st, &k.CooldownUntil, &k.LastError, &k.LastLatencyMs, &k.SuccessCount, &k.ErrorCount) == nil {
			k.Enabled = en != 0
			k.Status = KeyStatus(st)
			if plain, err := crypto.UnprotectKey(enc); err == nil {
				k.plaintext = plain
			}
			p.keys[k.ProviderID] = append(p.keys[k.ProviderID], &k)
		}
	}
	krows.Close()

	rrows, err := p.db.Query(`SELECT role,primary_provider,primary_model,fallback_provider,fallback_model FROM role_routing`)
	if err != nil {
		return err
	}
	for rrows.Next() {
		var r RoleRoute
		if rrows.Scan(&r.Role, &r.PrimaryProvider, &r.PrimaryModel, &r.FallbackProvider, &r.FallbackModel) == nil {
			p.routes[r.Role] = r
		}
	}
	rrows.Close()
	return nil
}

func (p *Pool) SetAmbientDensity(density int) {
	p.mu.Lock()
	defer p.mu.Unlock()
	if density < 0 {
		density = 0
	}
	if density > 100 {
		density = 100
	}
	p.density = density
}

// AllowAmbientCall implements a strict anti-spam Token Bucket controlled by "Densidade de Vida da Cidade":
// 0% disabled; 1..100% scales smoothly from 1 ambient event every 180s to 1 every 90s (max burst 1).
func (p *Pool) AllowAmbientCall() bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.density <= 0 {
		return false
	}
	now := time.Now()
	elapsed := now.Sub(p.lastRefill).Seconds()
	p.lastRefill = now

	intervalSec := 180.0 - (float64(p.density)/100.0)*90.0
	if intervalSec < 90.0 {
		intervalSec = 90.0
	}
	p.ambientQuota += elapsed / intervalSec
	if p.ambientQuota > 1.0 {
		p.ambientQuota = 1.0
	}
	if p.ambientQuota >= 1.0 {
		p.ambientQuota -= 1.0
		return true
	}
	return false
}

func isLocalProviderURL(baseURL string) bool {
	low := strings.ToLower(strings.TrimSpace(baseURL))
	return strings.HasPrefix(low, "http://127.0.0.1") ||
		strings.HasPrefix(low, "http://localhost") ||
		strings.HasPrefix(low, "http://[::1]")
}

// IsLocalServerHealthy verifies a keyless localhost HTTP server (kokoro, piper, ollama, etc.)
// actually responds HTTP 200 before allowing it as a candidate (cached for 15s).
func (p *Pool) IsLocalServerHealthy(baseURL string) bool {
	base := strings.TrimRight(strings.TrimSpace(baseURL), "/")
	if base == "" {
		return false
	}
	p.healthMu.Lock()
	if ent, ok := p.localHealth[base]; ok && time.Since(ent.checkedAt) < 15*time.Second {
		p.healthMu.Unlock()
		return ent.ok
	}
	p.healthMu.Unlock()

	client := &http.Client{Timeout: 350 * time.Millisecond}
	healthy := false
	for _, path := range []string{"/models", "/health", "/voices", ""} {
		resp, err := client.Get(base + path)
		if err != nil {
			// Connection refused / timeout -> server is not running on this port
			break
		}
		code := resp.StatusCode
		_ = resp.Body.Close()
		if code == http.StatusOK {
			healthy = true
			break
		}
	}

	p.healthMu.Lock()
	p.localHealth[base] = localHealthEntry{ok: healthy, checkedAt: time.Now()}
	p.healthMu.Unlock()
	return healthy
}

func (p *Pool) AddKey(providerID, label, plaintext string) (KeyEntry, error) {
	plaintext = strings.TrimSpace(plaintext)
	if plaintext == "" {
		return KeyEntry{}, errors.New("API key vazia")
	}
	if label == "" {
		label = "Chave " + providerID
	}
	enc, err := crypto.ProtectKey(plaintext)
	if err != nil {
		return KeyEntry{}, fmt.Errorf("dpapi encrypt: %w", err)
	}
	masked := crypto.MaskKey(plaintext)
	fp := crypto.Fingerprint(plaintext)
	now := time.Now().Unix()

	res, err := p.db.Exec(`INSERT INTO api_keys(provider_id,label,encrypted_key,masked_key,fingerprint,enabled,status,created_at) VALUES(?,?,?,?,?,1,'HEALTHY',?)`,
		providerID, label, enc, masked, fp, now)
	if err != nil {
		return KeyEntry{}, err
	}
	id, _ := res.LastInsertId()
	_ = p.Reload()
	return KeyEntry{
		ID:         id,
		ProviderID: providerID,
		Label:      label,
		MaskedKey:  masked,
		Enabled:    true,
		Status:     StatusHealthy,
		plaintext:  plaintext,
	}, nil
}

func (p *Pool) DeleteKey(id int64) error {
	if _, err := p.db.Exec(`DELETE FROM api_keys WHERE id=?`, id); err != nil {
		return err
	}
	return p.Reload()
}

func (p *Pool) ToggleKey(id int64, enabled bool) error {
	v := 0
	if enabled {
		v = 1
	}
	if _, err := p.db.Exec(`UPDATE api_keys SET enabled=?, status=CASE WHEN ?=1 AND status='INVALID' THEN 'HEALTHY' ELSE status END WHERE id=?`, v, v, id); err != nil {
		return err
	}
	return p.Reload()
}

func (p *Pool) UpdateProvider(id, baseURL, defaultModel string, enabled bool) error {
	v := 0
	if enabled {
		v = 1
	}
	_, err := p.db.Exec(`UPDATE api_providers SET base_url=?, default_model=?, enabled=? WHERE id=?`, baseURL, defaultModel, v, id)
	if err != nil {
		return err
	}
	p.healthMu.Lock()
	p.localHealth = make(map[string]localHealthEntry)
	p.healthMu.Unlock()
	return p.Reload()
}

func (p *Pool) UpdateRoleRoute(r RoleRoute) error {
	_, err := p.db.Exec(`
INSERT INTO role_routing(role,primary_provider,primary_model,fallback_provider,fallback_model)
VALUES(?,?,?,?,?)
ON CONFLICT(role) DO UPDATE SET
    primary_provider=excluded.primary_provider,
    primary_model=excluded.primary_model,
    fallback_provider=excluded.fallback_provider,
    fallback_model=excluded.fallback_model
`, r.Role, r.PrimaryProvider, r.PrimaryModel, r.FallbackProvider, r.FallbackModel)
	if err != nil {
		return err
	}
	return p.Reload()
}

// CandidatesForRole returns an ordered list of ready (Provider, Model, Key) candidates for failover.
func (p *Pool) CandidatesForRole(role string) []RouteCandidate {
	p.mu.Lock()
	defer p.mu.Unlock()

	now := time.Now().Unix()
	out := make([]RouteCandidate, 0, 8)
	seen := make(map[string]bool)

	addProvider := func(provID, model string) {
		pr, ok := p.providers[provID]
		if !ok || !pr.Enabled {
			return
		}
		if model == "" {
			model = pr.DefaultModel
		}
		if !pr.RequiresKey {
			if isLocalProviderURL(pr.BaseURL) && !p.IsLocalServerHealthy(pr.BaseURL) {
				return
			}
			tag := provID + "|" + model + "|0"
			if !seen[tag] {
				seen[tag] = true
				out = append(out, RouteCandidate{
					Provider: pr,
					Model:    model,
					KeyID:    0,
					KeyLabel: "Local / Sem Chave",
				})
			}
			return
		}
		list := p.keys[provID]
		if len(list) == 0 {
			return
		}
		start := p.rrIndex[provID] % len(list)
		p.rrIndex[provID] = (start + 1) % len(list)
		for off := 0; off < len(list); off++ {
			k := list[(start+off)%len(list)]
			if !k.Enabled || k.plaintext == "" || k.Status == StatusInvalid {
				continue
			}
			if k.Status == StatusCooldown && k.CooldownUntil > now {
				continue
			}
			if k.Status == StatusCooldown && k.CooldownUntil <= now {
				k.Status = StatusHealthy
				k.CooldownUntil = 0
			}
			tag := provID + "|" + model + "|" + strconv.FormatInt(k.ID, 10)
			if !seen[tag] {
				seen[tag] = true
				out = append(out, RouteCandidate{
					Provider: pr,
					Model:    model,
					KeyID:    k.ID,
					PlainKey: k.plaintext,
					KeyLabel: k.Label,
				})
			}
		}
	}

	if r, ok := p.routes[role]; ok {
		addProvider(r.PrimaryProvider, r.PrimaryModel)
		addProvider(r.FallbackProvider, r.FallbackModel)
	}
	// Append any remaining enabled providers of matching kind for deep automatic failover
	for _, pr := range p.providers {
		if !pr.Enabled {
			continue
		}
		if role == "stt" && strings.Contains(pr.Kind, "stt") {
			addProvider(pr.ID, pr.DefaultModel)
		} else if strings.HasPrefix(role, "tts") && strings.Contains(pr.Kind, "tts") {
			addProvider(pr.ID, pr.DefaultModel)
		} else if !strings.HasPrefix(role, "tts") && role != "stt" && strings.Contains(pr.Kind, "llm") {
			addProvider(pr.ID, pr.DefaultModel)
		}
	}
	return out
}

// CandidatesForProvider returns ready keys for a specific provider (e.g., when a voice profile specifies its TTS provider).
func (p *Pool) CandidatesForProvider(provID, model string) []RouteCandidate {
	p.mu.Lock()
	defer p.mu.Unlock()
	now := time.Now().Unix()
	pr, ok := p.providers[provID]
	if !ok || !pr.Enabled {
		return nil
	}
	if model == "" {
		model = pr.DefaultModel
	}
	if !pr.RequiresKey {
		if isLocalProviderURL(pr.BaseURL) && !p.IsLocalServerHealthy(pr.BaseURL) {
			return nil
		}
		return []RouteCandidate{{Provider: pr, Model: model, KeyID: 0, KeyLabel: "Local / Sem Chave"}}
	}
	list := p.keys[provID]
	if len(list) == 0 {
		return nil
	}
	out := make([]RouteCandidate, 0, len(list))
	start := p.rrIndex[provID] % len(list)
	p.rrIndex[provID] = (start + 1) % len(list)
	for off := 0; off < len(list); off++ {
		k := list[(start+off)%len(list)]
		if !k.Enabled || k.plaintext == "" || k.Status == StatusInvalid {
			continue
		}
		if k.Status == StatusCooldown && k.CooldownUntil > now {
			continue
		}
		if k.Status == StatusCooldown && k.CooldownUntil <= now {
			k.Status = StatusHealthy
			k.CooldownUntil = 0
		}
		out = append(out, RouteCandidate{
			Provider: pr,
			Model:    model,
			KeyID:    k.ID,
			PlainKey: k.plaintext,
			KeyLabel: k.Label,
		})
	}
	return out
}

func (p *Pool) ReportSuccess(keyID int64, latencyMs int64) {
	if keyID <= 0 {
		return
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	for _, list := range p.keys {
		for _, k := range list {
			if k.ID == keyID {
				k.Status = StatusHealthy
				k.CooldownUntil = 0
				k.LastError = ""
				k.LastLatencyMs = latencyMs
				k.SuccessCount++
				_, _ = p.db.Exec(`UPDATE api_keys SET status='HEALTHY', cooldown_until=0, last_error='', last_latency_ms=?, success_count=success_count+1 WHERE id=?`, latencyMs, keyID)
				return
			}
		}
	}
}

func (p *Pool) ReportFailure(keyID int64, statusCode int, headers http.Header, errMsg string) {
	if keyID <= 0 {
		return
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	now := time.Now().Unix()

	nextStatus := StatusDegraded
	cooldownSec := int64(5)
	switch {
	case statusCode == http.StatusUnauthorized || statusCode == http.StatusForbidden:
		nextStatus = StatusInvalid
		cooldownSec = 0
	case statusCode == http.StatusTooManyRequests:
		nextStatus = StatusCooldown
		cooldownSec = parseRetryAfterSeconds(headers)
		if cooldownSec <= 0 {
			cooldownSec = 20
		}
	case statusCode == http.StatusRequestEntityTooLarge:
		nextStatus = StatusCooldown
		cooldownSec = 5
	case statusCode >= 500 || statusCode == 0:
		nextStatus = StatusCooldown
		cooldownSec = 8
	}

	until := int64(0)
	if cooldownSec > 0 {
		until = now + cooldownSec
	}

	for _, list := range p.keys {
		for _, k := range list {
			if k.ID == keyID {
				k.Status = nextStatus
				k.CooldownUntil = until
				k.LastError = trimErr(errMsg)
				k.ErrorCount++
				_, _ = p.db.Exec(`UPDATE api_keys SET status=?, cooldown_until=?, last_error=?, error_count=error_count+1 WHERE id=?`,
					string(nextStatus), until, k.LastError, keyID)
				return
			}
		}
	}
}

// Snapshot returns providers, live key statuses (never plaintext!), and role routing for HUD/Web Dashboard.
func (p *Pool) Snapshot() map[string]any {
	p.mu.Lock()
	defer p.mu.Unlock()
	now := time.Now().Unix()

	provs := make([]ProviderInfo, 0, len(p.providers))
	for _, pr := range p.providers {
		provs = append(provs, pr)
	}

	allKeys := make([]KeyEntry, 0)
	for _, list := range p.keys {
		for _, k := range list {
			cp := *k
			cp.plaintext = ""
			if cp.Status == StatusCooldown && cp.CooldownUntil > now {
				cp.CooldownLeftS = cp.CooldownUntil - now
			} else if cp.Status == StatusCooldown && cp.CooldownUntil <= now {
				cp.Status = StatusHealthy
				cp.CooldownUntil = 0
				cp.CooldownLeftS = 0
			}
			allKeys = append(allKeys, cp)
		}
	}

	routes := make([]RoleRoute, 0, len(p.routes))
	for _, r := range p.routes {
		routes = append(routes, r)
	}

	return map[string]any{
		"providers": provs,
		"keys":      allKeys,
		"routes":    routes,
	}
}

// CompactSnapshot returns a strictly < 8 KB payload for VISE Event Bus key health sync.
func (p *Pool) CompactSnapshot() map[string]any {
	p.mu.Lock()
	defer p.mu.Unlock()
	now := time.Now().Unix()

	keysOut := make([]map[string]any, 0, 12)
	for _, list := range p.keys {
		for _, k := range list {
			if len(keysOut) >= 12 {
				break
			}
			st := k.Status
			cdLeft := int64(0)
			if st == StatusCooldown && k.CooldownUntil > now {
				cdLeft = k.CooldownUntil - now
			} else if st == StatusCooldown && k.CooldownUntil <= now {
				st = StatusHealthy
			}
			le := k.LastError
			if len(le) > 60 {
				le = le[:57] + "..."
			}
			keysOut = append(keysOut, map[string]any{
				"provider_id":     k.ProviderID,
				"label":           k.Label,
				"masked_key":      k.MaskedKey,
				"status":          st,
				"cooldown_left_s": cdLeft,
				"last_latency_ms": k.LastLatencyMs,
				"success_count":   k.SuccessCount,
				"error_count":     k.ErrorCount,
				"last_error":      le,
			})
		}
	}

	routesOut := make([]map[string]string, 0, len(p.routes))
	for _, r := range p.routes {
		routesOut = append(routesOut, map[string]string{
			"role":             r.Role,
			"primary_provider": r.PrimaryProvider,
			"primary_model":    r.PrimaryModel,
		})
	}

	return map[string]any{
		"keys":   keysOut,
		"routes": routesOut,
	}
}

// ParseRetryAfterSeconds extracts cooldown duration from Retry-After or x-ratelimit-reset headers.
func parseRetryAfterSeconds(h http.Header) int64 {
	if h == nil {
		return 0
	}
	if ra := strings.TrimSpace(h.Get("Retry-After")); ra != "" {
		if sec, err := strconv.ParseInt(ra, 10, 64); err == nil && sec > 0 {
			return sec
		}
		if t, err := http.ParseTime(ra); err == nil {
			diff := int64(time.Until(t).Seconds())
			if diff > 0 {
				return diff
			}
		}
	}
	for _, hdr := range []string{"x-ratelimit-reset-requests", "x-ratelimit-reset-tokens", "x-ratelimit-reset"} {
		val := strings.TrimSpace(h.Get(hdr))
		if val == "" {
			continue
		}
		if d, err := time.ParseDuration(val); err == nil && d > 0 {
			sec := int64(d.Seconds())
			if sec < 1 {
				sec = 1
			}
			return sec
		}
		if sec, err := strconv.ParseInt(val, 10, 64); err == nil && sec > 0 {
			// If unix epoch timestamp
			if sec > 1_700_000_000 {
				diff := sec - time.Now().Unix()
				if diff > 0 {
					return diff
				}
			}
			return sec
		}
	}
	return 0
}

func trimErr(s string) string {
	if len(s) > 180 {
		return s[:180]
	}
	return s
}
