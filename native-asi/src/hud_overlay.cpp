#include "hud_overlay.h"
#include "../include/json_min.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace leonida::hud {

namespace {
size_t utf8_codepoints(const std::string& s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0u) != 0x80u) ++count;
    }
    return count;
}

std::string utf8_truncate(const std::string& s, size_t max_cp) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0u) != 0x80u) {
            if (count == max_cp) break;
            ++count;
        }
        ++i;
    }
    return s.substr(0, i);
}
} // namespace

std::vector<std::string> wrap_subtitle_lines(const std::string& text, size_t max_chars_per_line, size_t max_lines) {
    std::vector<std::string> lines;
    if (text.empty() || max_lines == 0 || max_chars_per_line < 10) return lines;

    std::vector<std::string> words;
    std::string cur;
    for (char ch : text) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (!cur.empty()) {
                words.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));

    std::string line;
    for (size_t idx = 0; idx < words.size(); ++idx) {
        const std::string& w = words[idx];
        std::string cand = line.empty() ? w : (line + " " + w);
        if (utf8_codepoints(cand) <= max_chars_per_line) {
            line = std::move(cand);
            continue;
        }

        if (line.empty()) {
            line = utf8_truncate(w, max_chars_per_line);
        }

        if (lines.size() + 1 == max_lines) {
            while (idx < words.size()) {
                std::string try_add = line + " " + words[idx];
                if (utf8_codepoints(try_add) + 3 <= max_chars_per_line) {
                    line = std::move(try_add);
                    ++idx;
                } else {
                    break;
                }
            }
            if (idx < words.size()) {
                if (utf8_codepoints(line) + 3 > max_chars_per_line) {
                    line = utf8_truncate(line, max_chars_per_line - 3);
                }
                line += "...";
            }
            lines.push_back(std::move(line));
            line.clear();
            break;
        }

        lines.push_back(std::move(line));
        line = w;
        if (utf8_codepoints(line) > max_chars_per_line) {
            line = utf8_truncate(line, max_chars_per_line);
        }
    }
    if (!line.empty() && lines.size() < max_lines) {
        lines.push_back(std::move(line));
    }
    return lines;
}

bool should_display_hud(const HudGate& gate, const HudSnapshot& s, uint64_t now_ms) {
    if (!gate.game_focused || gate.ui_blocked || gate.phone_open) {
        return false;
    }
    if (s.fallback_menu_open || s.fallback_typing_open) {
        return true;
    }
    if (s.phase != "idle") {
        return true;
    }
    if (!s.subtitle.empty() && now_ms < s.subtitle_until_ms) {
        return true;
    }
    if (!s.toast_text.empty() && now_ms < s.toast_until_ms) {
        return true;
    }
    return false;
}

bool should_autoclose_session(const std::string& phase, bool target_valid, float target_distance_m, uint64_t last_activity_ms, uint64_t now_ms) {
    if (phase == "idle") {
        return false;
    }
    if (target_valid && target_distance_m > 10.0f) {
        return true;
    }
    if (phase != "recording" && last_activity_ms > 0 && now_ms >= last_activity_ms && (now_ms - last_activity_ms) >= 12000) {
        return true;
    }
    return false;
}

void HudOverlay::update_from_json(const std::string& json_str, bool daemon_connected) {
    std::lock_guard<std::mutex> lk(mu_);
    const uint64_t now = GetTickCount64();
    std::string next_phase = json::extract_string(json_str, "phase", "idle");
    if (next_phase != state_.phase) {
        state_.phase_started_ms = now;
    }
    state_.last_activity_ms = now;
    state_.daemon_connected = daemon_connected;
    state_.phase        = next_phase;
    state_.vu_level     = static_cast<float>(json::extract_number(json_str, "vu_level", 0.0));
    state_.duration_sec = static_cast<float>(json::extract_number(json_str, "duration_sec", 0.0));
    std::string tname   = json::extract_string(json_str, "target_name", "");
    if (!tname.empty() || next_phase == "idle") {
        if (!tname.empty()) {
            state_.target_name = tname;
        } else if (state_.subtitle.empty() && json::extract_string(json_str, "subtitle", "").empty()) {
            state_.target_name.clear();
        }
    }
    std::string tgen = json::extract_string(json_str, "target_gender", "");
    if (!tgen.empty()) state_.target_gender = tgen;
    else if (next_phase == "idle" && state_.subtitle.empty()) state_.target_gender.clear();

    std::string sub = json::extract_string(json_str, "subtitle", "");
    std::string toast = json::extract_string(json_str, "toast_text", "");
    std::string errt = json::extract_string(json_str, "error_text", "");
    if (toast.empty() && !errt.empty()) {
        toast = errt;
    }

    state_.transcript   = json::extract_string(json_str, "transcript", "");
    if (!sub.empty()) {
        state_.subtitle = sub;
        state_.subtitle_until_ms = now + 4500;
    } else if (next_phase != "idle") {
        state_.subtitle.clear();
        state_.subtitle_until_ms = 0;
    }

    if (!toast.empty()) {
        state_.toast_text = toast;
        state_.toast_until_ms = now + 4500;
    } else if (next_phase == "recording") {
        state_.toast_text.clear();
        state_.toast_until_ms = 0;
    }

    state_.mood         = json::extract_string(json_str, "mood", "");
    state_.provider     = json::extract_string(json_str, "provider", "");
    state_.latency_ms   = static_cast<int>(json::extract_number(json_str, "latency_ms", 0.0));
    state_.error_text   = errt;
}

void HudOverlay::set_local_recording(const std::string& target_name, const std::string& target_gender, const std::string& target_role) {
    std::lock_guard<std::mutex> lk(mu_);
    const uint64_t now = GetTickCount64();
    state_.phase = "recording";
    state_.phase_started_ms = now;
    state_.last_activity_ms = now;
    state_.target_name = target_name;
    state_.target_gender = target_gender;
    state_.target_role = target_role;
    state_.vu_level = 0.06f;
    state_.duration_sec = 0.0f;
    state_.subtitle.clear();
    state_.subtitle_until_ms = 0;
    state_.toast_text.clear();
    state_.toast_until_ms = 0;
    state_.error_text.clear();
}

void HudOverlay::set_focused_target(const FocusedTargetInfo& info) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.focused = info;
    if (info.valid && (state_.target_gender.empty() || state_.target_name == info.name)) {
        state_.target_gender = info.gender;
        state_.target_role = info.role_ptbr;
    }
}

void HudOverlay::set_daemon_status(bool connected) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.daemon_connected = connected;
}

void HudOverlay::set_gate(const HudGate& gate) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.gate = gate;
}

void HudOverlay::set_fallback_state(bool menu_open, bool typing_open, int cursor, bool ambient_voice, bool vision, int density) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.fallback_menu_open = menu_open;
    state_.fallback_typing_open = typing_open;
    state_.fallback_cursor = cursor;
    state_.fallback_ambient_voice = ambient_voice;
    state_.fallback_vision = vision;
    state_.fallback_density = density;
}

void HudOverlay::reset_to_idle() {
    std::lock_guard<std::mutex> lk(mu_);
    state_.phase = "idle";
    state_.vu_level = 0.0f;
    state_.duration_sec = 0.0f;
    state_.transcript.clear();
    state_.subtitle.clear();
    state_.subtitle_until_ms = 0;
    state_.toast_text.clear();
    state_.toast_until_ms = 0;
    state_.error_text.clear();
}

HudSnapshot HudOverlay::snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_;
}

void HudOverlay::render(const vise_draw_api_v1* draw) const {
    (void)draw;
}

} // namespace leonida::hud
