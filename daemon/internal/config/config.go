package config

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
)

// KeybindConfig stores Windows Virtual-Key codes (defaults strictly outside F1-F12).
type KeybindConfig struct {
	PTTKey       uint32 `json:"ptt_key"`       // Default 0x60 (Numpad 0)
	HUDToggleKey uint32 `json:"hud_toggle_key"` // Default 0x6A (Numpad *)
	TextChatKey  uint32 `json:"text_chat_key"`  // Default 0x6D (Numpad -)
	CancelKey    uint32 `json:"cancel_key"`     // Default 0x67 (Numpad 7)
}

// RuntimeConfig holds live-editable configuration synchronized with HUD & Dashboard.
type RuntimeConfig struct {
	Language            string        `json:"language"`
	HTTPPort            int           `json:"http_port"`
	AllowLAN            bool          `json:"allow_lan"`
	CityLifeDensity     int           `json:"city_life_density"`   // 0..100 slider
	AmbientVoiceEnabled bool          `json:"ambient_voice_enabled"` // Speak NPC-NPC street conversations out loud in 3D
	AmbientIntervalMs   int           `json:"ambient_interval_ms"` // Derived or overridden
	MicDeviceID         int           `json:"mic_device_id"`       // -1 = default Windows mic
	MasterVolume        float64       `json:"master_volume"`       // 0.0..2.0
	MaxContextTokens    int           `json:"max_context_tokens"`  // 1200..4000
	EnableLipSync       bool          `json:"enable_lipsync"`
	EnableSpatial3D     bool          `json:"enable_spatial_3d"`
	VisionEnabled       bool          `json:"vision_enabled"`
	Keybinds            KeybindConfig `json:"keybinds"`
}

// DefaultConfig returns sensible PT-BR defaults with conflict-free Numpad keybinds.
func DefaultConfig() RuntimeConfig {
	return RuntimeConfig{
		Language:            "pt-BR",
		HTTPPort:            8787,
		AllowLAN:            false,
		CityLifeDensity:     45,
		AmbientVoiceEnabled: true,
		AmbientIntervalMs:   22000,
		MicDeviceID:         -1,
		MasterVolume:        1.0,
		MaxContextTokens:    2200,
		EnableLipSync:       true,
		EnableSpatial3D:     true,
		VisionEnabled:       true,
		Keybinds: KeybindConfig{
			PTTKey:       0x62, // VK_NUMPAD2 (Numpad 2)
			HUDToggleKey: 0x63, // VK_NUMPAD3 (Numpad 3)
			TextChatKey:  0x6F, // VK_DIVIDE (Numpad /)
			CancelKey:    0x6A, // VK_MULTIPLY (Numpad *)
		},
	}
}

// IsFunctionKey returns true for VK_F1..VK_F24 (0x70..0x87).
func IsFunctionKey(vk uint32) bool {
	return vk >= 0x70 && vk <= 0x87
}

// Validate checks safety invariants on RuntimeConfig.
func (c *RuntimeConfig) Validate() error {
	if c.CityLifeDensity < 0 {
		c.CityLifeDensity = 0
	}
	if c.CityLifeDensity > 100 {
		c.CityLifeDensity = 100
	}
	if c.MaxContextTokens < 800 {
		c.MaxContextTokens = 800
	}
	if c.MaxContextTokens > 6000 {
		c.MaxContextTokens = 6000
	}
	if c.MasterVolume < 0 {
		c.MasterVolume = 0
	}
	if c.MasterVolume > 2.0 {
		c.MasterVolume = 2.0
	}
	if c.Language != "pt-BR" && c.Language != "en-US" {
		c.Language = "pt-BR"
	}
	return nil
}

// LocaleBundle stores loaded i18n JSON maps.
type LocaleBundle struct {
	mu      sync.RWMutex
	locales map[string]map[string]any
}

func LoadLocales(dir string) *LocaleBundle {
	lb := &LocaleBundle{
		locales: make(map[string]map[string]any),
	}
	for _, code := range []string{"pt-BR", "en-US"} {
		path := filepath.Join(dir, code+".json")
		raw, err := os.ReadFile(path)
		if err != nil {
			continue
		}
		var parsed map[string]any
		if json.Unmarshal(raw, &parsed) == nil {
			lb.locales[code] = parsed
		}
	}
	return lb
}

func (lb *LocaleBundle) Get(lang, dotKey, fallback string) string {
	lb.mu.RLock()
	defer lb.mu.RUnlock()
	tree, ok := lb.locales[lang]
	if !ok {
		tree = lb.locales["pt-BR"]
	}
	if tree == nil {
		return fallback
	}
	parts := strings.Split(dotKey, ".")
	var cur any = tree
	for _, p := range parts {
		m, ok := cur.(map[string]any)
		if !ok {
			return fallback
		}
		cur, ok = m[p]
		if !ok {
			return fallback
		}
	}
	if s, ok := cur.(string); ok && s != "" {
		return s
	}
	return fallback
}

func (lb *LocaleBundle) Raw(lang string) map[string]any {
	lb.mu.RLock()
	defer lb.mu.RUnlock()
	if m, ok := lb.locales[lang]; ok {
		return m
	}
	if m, ok := lb.locales["pt-BR"]; ok {
		return m
	}
	return map[string]any{}
}

// FormatKeyName returns a friendly name for common Windows VK codes.
func FormatKeyName(vk uint32) string {
	switch vk {
	case 0x60:
		return "Numpad 0"
	case 0x61:
		return "Numpad 1"
	case 0x62:
		return "Numpad 2"
	case 0x63:
		return "Numpad 3"
	case 0x64:
		return "Numpad 4"
	case 0x65:
		return "Numpad 5"
	case 0x66:
		return "Numpad 6"
	case 0x67:
		return "Numpad 7"
	case 0x68:
		return "Numpad 8"
	case 0x69:
		return "Numpad 9"
	case 0x6A:
		return "Numpad *"
	case 0x6B:
		return "Numpad +"
	case 0x6D:
		return "Numpad -"
	case 0x6E:
		return "Numpad ."
	case 0x6F:
		return "Numpad /"
	default:
		return fmt.Sprintf("VK_0x%02X", vk)
	}
}
