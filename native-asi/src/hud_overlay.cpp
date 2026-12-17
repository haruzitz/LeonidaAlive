#include "hud_overlay.h"
#include "../include/json_min.h"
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

    // Normalize newlines to spaces and split into words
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
            // Very long single token
            line = utf8_truncate(w, max_chars_per_line);
        }

        if (lines.size() + 1 == max_lines) {
            // Last allowed line: append as much as fits and add "..."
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

void HudOverlay::set_text_chat_state(bool open, const std::string& buffer, const std::string& target_name) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.text_chat_open = open;
    state_.text_chat_buffer = buffer;
    state_.text_chat_target = target_name;
}

void HudOverlay::render(const vise_draw_api_v1* draw) const {
    if (!draw || draw->viewport_width < 100.0f) return;

    HudSnapshot s;
    {
        std::lock_guard<std::mutex> lk(mu_);
        s = state_;
    }

    // 1. In-Game Quick Text Chat Modal (toggled via Numpad /)
    if (s.text_chat_open) {
        float cw = 600.0f;
        float ch = 82.0f;
        float cx = (draw->viewport_width - cw) * 0.5f;
        float cy = draw->viewport_height - ch - 165.0f;
        draw->draw_rect(draw->ctx, cx, cy, cw, ch, 0.05f, 0.07f, 0.13f, 0.94f, 12.0f);
        draw->draw_rect_outline(draw->ctx, cx, cy, cw, ch, 0.0f, 0.90f, 1.0f, 0.95f, 12.0f, 2.0f);

        std::string title = "CHAT RÁPIDO -> " + (s.text_chat_target.empty() ? "Cidadão Próximo" : s.text_chat_target) +
                            "   [Enter = Enviar | Esc = Cancelar]";
        draw->draw_text(draw->ctx, cx + 16.0f, cy + 10.0f, vise_str_view_t{title.data(), title.size()},
                        0.88f, 0.0f, 0.90f, 1.0f, 1.0f, VISE_TEXT_ALIGN_LEFT);

        draw->draw_rect(draw->ctx, cx + 14.0f, cy + 36.0f, cw - 28.0f, 34.0f, 0.02f, 0.03f, 0.06f, 0.95f, 6.0f);
        std::string shown = s.text_chat_buffer + "_";
        draw->draw_text(draw->ctx, cx + 22.0f, cy + 44.0f, vise_str_view_t{shown.data(), shown.size()},
                        0.96f, 0.96f, 0.98f, 1.0f, 1.0f, VISE_TEXT_ALIGN_LEFT);
    }

    if (s.phase == "idle") {
        if (!s.daemon_connected) {
            float pw = 290.0f, ph = 28.0f;
            float px = (draw->viewport_width - pw) * 0.5f;
            float py = 24.0f;
            draw->draw_rect(draw->ctx, px, py, pw, ph, 0.08f, 0.09f, 0.14f, 0.78f, 14.0f);
            const char* msg = "Leonida Alive: conectando ao daemon...";
            draw->draw_text(draw->ctx, px + pw * 0.5f, py + 7.0f, vise_str_view_t{msg, std::strlen(msg)},
                            0.85f, 0.96f, 0.65f, 0.25f, 0.95f, VISE_TEXT_ALIGN_CENTER);
        }
        return;
    }

    std::string raw_subline;
    if (!s.subtitle.empty()) {
        raw_subline = "\"" + s.subtitle + "\"";
    } else if (!s.transcript.empty()) {
        raw_subline = "Você: \"" + s.transcript + "\"";
    } else if (!s.error_text.empty()) {
        raw_subline = s.error_text;
    }

    auto wrapped = wrap_subtitle_lines(raw_subline, 70, 3);

    float pill_w = 600.0f;
    float pill_h = wrapped.empty() ? 44.0f : (46.0f + static_cast<float>(wrapped.size()) * 22.0f);
    float px = (draw->viewport_width - pill_w) * 0.5f;
    float py = draw->viewport_height - pill_h - 60.0f;

    float ar = 0.0f, ag = 0.90f, ab = 1.0f;
    std::string header;
    if (s.phase == "recording") {
        ar = 1.0f; ag = 0.18f; ab = 0.58f;
        char buf[220];
        std::snprintf(buf, sizeof(buf), "GRAVANDO... %.1fs  |  Alvo: %s",
            s.duration_sec, s.target_name.empty() ? "Cidadão Próximo" : s.target_name.c_str());
        header = buf;
    } else if (s.phase == "transcribing") {
        ar = 0.0f; ag = 0.90f; ab = 1.0f;
        header = "TRANSCREVENDO VOZ (PT-BR)...";
    } else if (s.phase == "thinking") {
        ar = 0.69f; ag = 0.15f; ab = 1.0f;
        char buf[220];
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
    } else if (s.phase == "ambient") {
        ar = 0.35f; ag = 0.78f; ab = 0.98f;
        char buf[220];
        std::snprintf(buf, sizeof(buf), "CONVERSA DE RUA • %s",
            s.target_name.empty() ? "Moradores" : s.target_name.c_str());
        header = buf;
    } else {
        ar = 0.94f; ag = 0.27f; ab = 0.27f;
        header = "ERRO NA IA (Fallback ativo)";
    }

    float bg_alpha = (s.phase == "ambient") ? 0.78f : 0.90f;
    draw->draw_rect(draw->ctx, px, py, pill_w, pill_h, 0.05f, 0.06f, 0.11f, bg_alpha, 14.0f);
    draw->draw_rect_outline(draw->ctx, px, py, pill_w, pill_h, ar, ag, ab, 0.88f, 14.0f, 1.8f);
    draw->draw_text(draw->ctx, px + 16.0f, py + 11.0f, vise_str_view_t{header.data(), header.size()},
                    0.95f, ar, ag, ab, 1.0f, VISE_TEXT_ALIGN_LEFT);

    if (s.phase == "recording") {
        float vu = std::clamp(s.vu_level, 0.0f, 1.0f);
        int active_bars = static_cast<int>(vu * 12.0f + 0.5f);
        float bx0 = px + pill_w - 150.0f;
        float by0 = py + 13.0f;
        for (int i = 0; i < 12; ++i) {
            float alpha = (i < active_bars) ? 0.95f : 0.22f;
            draw->draw_rect(draw->ctx, bx0 + i * 11.0f, by0, 7.0f, 14.0f, ar, ag, ab, alpha, 2.0f);
        }
    }

    for (size_t i = 0; i < wrapped.size(); ++i) {
        const std::string& ln = wrapped[i];
        draw->draw_text(draw->ctx, px + 16.0f, py + 38.0f + static_cast<float>(i) * 21.0f,
                        vise_str_view_t{ln.data(), ln.size()},
                        0.92f, 0.95f, 0.97f, 1.0f, 0.98f, VISE_TEXT_ALIGN_LEFT);
    }
}

} // namespace leonida::hud
