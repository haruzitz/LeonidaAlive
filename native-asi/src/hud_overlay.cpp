#include "hud_overlay.h"
#include "../include/json_min.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace leonida::hud {

void HudOverlay::update_from_json(const std::string& json_str, bool daemon_connected) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.daemon_connected = daemon_connected;
    state_.phase        = json::extract_string(json_str, "phase", "idle");
    state_.vu_level     = static_cast<float>(json::extract_number(json_str, "vu_level", 0.0));
    state_.duration_sec = static_cast<float>(json::extract_number(json_str, "duration_sec", 0.0));
    state_.target_name  = json::extract_string(json_str, "target_name", "");
    state_.transcript   = json::extract_string(json_str, "transcript", "");
    state_.subtitle     = json::extract_string(json_str, "subtitle", "");
    state_.mood         = json::extract_string(json_str, "mood", "");
    state_.provider     = json::extract_string(json_str, "provider", "");
    state_.latency_ms   = static_cast<int>(json::extract_number(json_str, "latency_ms", 0.0));
    state_.error_text   = json::extract_string(json_str, "error_text", "");
}

void HudOverlay::set_local_recording(const std::string& target_name) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.phase = "recording";
    state_.target_name = target_name;
    state_.vu_level = 0.05f;
    state_.duration_sec = 0.0f;
    state_.error_text.clear();
}

void HudOverlay::set_daemon_status(bool connected) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.daemon_connected = connected;
}

void HudOverlay::render(const vise_draw_api_v1* draw) const {
    if (!draw || draw->viewport_width < 100.0f) return;

    HudSnapshot s;
    {
        std::lock_guard<std::mutex> lk(mu_);
        s = state_;
    }

    if (s.phase == "idle") {
        // Discrete status dot when daemon is offline so player is never confused
        if (!s.daemon_connected) {
            float pw = 290.0f, ph = 28.0f;
            float px = (draw->viewport_width - pw) * 0.5f;
            float py = 24.0f;
            draw->draw_rect(draw->ctx, px, py, pw, ph, 0.08f, 0.09f, 0.14f, 0.78f, 14.0f);
            const char* msg = "Leonida Alive: conectando ao daemon...";
            draw->draw_text(draw->ctx, px + pw * 0.5f, py + 7.0f, vise_str_view_t{msg, std::strlen(msg)}, 0.85f, 0.96f, 0.65f, 0.25f, 0.95f, VISE_TEXT_ALIGN_CENTER);
        }
        return;
    }

    float pill_w = 540.0f;
    float pill_h = (s.subtitle.empty() && s.transcript.empty() && s.error_text.empty()) ? 44.0f : 76.0f;
    float px = (draw->viewport_width - pill_w) * 0.5f;
    float py = draw->viewport_height - pill_h - 68.0f;

    float ar = 0.0f, ag = 0.90f, ab = 1.0f;
    std::string header;
    if (s.phase == "recording") {
        ar = 1.0f; ag = 0.18f; ab = 0.58f;
        char buf[192];
        std::snprintf(buf, sizeof(buf), "GRAVANDO... %.1fs  |  Alvo: %s",
            s.duration_sec, s.target_name.empty() ? "NPC Próximo" : s.target_name.c_str());
        header = buf;
    } else if (s.phase == "transcribing") {
        ar = 0.0f; ag = 0.90f; ab = 1.0f;
        header = "TRANSCREVENDO VOZ (PT-BR)...";
    } else if (s.phase == "thinking") {
        ar = 0.69f; ag = 0.15f; ab = 1.0f;
        char buf[192];
        std::snprintf(buf, sizeof(buf), "%s PENSANDO...", s.target_name.empty() ? "NPC" : s.target_name.c_str());
        header = buf;
    } else if (s.phase == "speaking") {
        ar = 0.13f; ag = 0.80f; ab = 0.45f;
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s (%s • %dms • %s)",
            s.target_name.empty() ? "NPC" : s.target_name.c_str(),
            s.mood.empty() ? "neutro" : s.mood.c_str(),
            s.latency_ms,
            s.provider.empty() ? "IA" : s.provider.c_str());
        header = buf;
    } else {
        ar = 0.94f; ag = 0.27f; ab = 0.27f;
        header = "ERRO NA IA (Fallback ativo)";
    }

    draw->draw_rect(draw->ctx, px, py, pill_w, pill_h, 0.05f, 0.06f, 0.11f, 0.88f, 14.0f);
    draw->draw_rect_outline(draw->ctx, px, py, pill_w, pill_h, ar, ag, ab, 0.90f, 14.0f, 1.8f);
    draw->draw_text(draw->ctx, px + 16.0f, py + 11.0f, vise_str_view_t{header.data(), header.size()}, 0.95f, ar, ag, ab, 1.0f, VISE_TEXT_ALIGN_LEFT);

    // Live 12-bar VU meter during recording
    if (s.phase == "recording") {
        float vu = std::clamp(s.vu_level, 0.0f, 1.0f);
        int active_bars = static_cast<int>(vu * 12.0f + 0.5f);
        float bx0 = px + pill_w - 150.0f;
        float by0 = py + 13.0f;
        for (int i = 0; i < 12; ++i) {
            float bh = 14.0f;
            float alpha = (i < active_bars) ? 0.95f : 0.22f;
            draw->draw_rect(draw->ctx, bx0 + i * 11.0f, by0, 7.0f, bh, ar, ag, ab, alpha, 2.0f);
        }
    }

    std::string subline;
    if (!s.subtitle.empty()) {
        subline = "\"" + s.subtitle + "\"";
    } else if (!s.transcript.empty()) {
        subline = "Você: \"" + s.transcript + "\"";
    } else if (!s.error_text.empty()) {
        subline = s.error_text;
    }

    if (!subline.empty()) {
        if (subline.size() > 88) {
            subline = subline.substr(0, 85) + "...";
        }
        draw->draw_text(draw->ctx, px + 16.0f, py + 38.0f, vise_str_view_t{subline.data(), subline.size()}, 0.92f, 0.95f, 0.97f, 1.0f, 0.98f, VISE_TEXT_ALIGN_LEFT);
    }
}

} // namespace leonida::hud
