#pragma once
#include "../third_party/vise/vise.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace leonida::hud {

struct FocusedTargetInfo {
    bool valid = false;
    uint32_t short_id = 0;
    std::string name;
    std::string gender;     // "male" | "female"
    std::string role_ptbr;  // "Policial", "Morador", etc.
    float distance = 0.0f;
};

struct HudGate {
    bool game_focused = true;
    bool ui_blocked = false;
    bool phone_open = false;
};

struct HudSnapshot {
    std::string phase = "idle"; // idle | recording | transcribing | thinking | speaking | ambient | error
    float vu_level = 0.0f;
    float duration_sec = 0.0f;
    std::string target_name;
    std::string target_gender;
    std::string target_role;
    std::string transcript;
    std::string subtitle;
    std::string toast_text;
    std::string mood;
    std::string provider;
    int latency_ms = 0;
    std::string error_text;
    bool daemon_connected = false;
    uint64_t phase_started_ms = 0;
    uint64_t last_activity_ms = 0;
    uint64_t subtitle_until_ms = 0;
    uint64_t toast_until_ms = 0;
    bool fallback_menu_open = false;
    bool fallback_typing_open = false;
    int fallback_cursor = 0;
    bool fallback_ambient_voice = true;
    bool fallback_vision = true;
    int fallback_density = 45;
    HudGate gate{};
    FocusedTargetInfo focused;
};

// Pure UTF-8 word-wrapping helper (2-3 lines without mid-character slicing; unit-tested)
std::vector<std::string> wrap_subtitle_lines(const std::string& text, size_t max_chars_per_line = 70, size_t max_lines = 3);

// Pure HUD visibility & session auto-close helpers (unit-tested independently without game host)
bool should_display_hud(const HudGate& gate, const HudSnapshot& s, uint64_t now_ms);
bool should_autoclose_session(const std::string& phase, bool target_valid, float target_distance_m, uint64_t last_activity_ms, uint64_t now_ms);

class HudOverlay {
public:
    void update_from_json(const std::string& json_str, bool daemon_connected);
    void set_local_recording(const std::string& target_name, const std::string& target_gender, const std::string& target_role);
    void set_focused_target(const FocusedTargetInfo& info);
    void set_daemon_status(bool connected);
    void set_gate(const HudGate& gate);
    void set_fallback_state(bool menu_open, bool typing_open, int cursor, bool ambient_voice, bool vision, int density);
    void reset_to_idle();
    HudSnapshot snapshot() const;

    // No-op when Win32GdiOverlay renders cleanly outside DX12 swapchain
    void render(const vise_draw_api_v1* draw) const;

private:
    mutable std::mutex mu_;
    HudSnapshot state_;
};

} // namespace leonida::hud
