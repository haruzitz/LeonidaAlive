#include "win32_gdi_overlay.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace leonida::hud {

namespace {

constexpr wchar_t kOverlayClassName[] = L"LeonidaAliveGdiOverlayV13";

struct BestWinSearch {
    DWORD pid = 0;
    HWND best = nullptr;
    long best_area = 0;
};

BOOL CALLBACK enum_game_win_cb(HWND h, LPARAM lp) {
    auto* s = reinterpret_cast<BestWinSearch*>(lp);
    DWORD wpid = 0;
    GetWindowThreadProcessId(h, &wpid);
    if (wpid != s->pid || !IsWindowVisible(h) || IsIconic(h)) return TRUE;

    wchar_t cls[64]{};
    if (GetClassNameW(h, cls, 63) > 0 && std::wcscmp(cls, kOverlayClassName) == 0) {
        return TRUE;
    }
    RECT rc{};
    if (GetClientRect(h, &rc)) {
        long w = rc.right - rc.left;
        long hgt = rc.bottom - rc.top;
        if (w >= 400 && hgt >= 300 && (w * hgt) > s->best_area) {
            s->best = h;
            s->best_area = w * hgt;
        }
    }
    return TRUE;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string gender_badge_ptbr(const std::string& g) {
    if (g == "female" || g == "F" || g == "f") return "Mulher";
    if (g == "male" || g == "M" || g == "m") return "Homem";
    return "";
}

Gdiplus::Color mood_accent_color(const std::string& mood, BYTE alpha = 255) {
    if (mood == "irritado" || mood == "angry")         return Gdiplus::Color(alpha, 255, 92, 98);
    if (mood == "alegre" || mood == "happy")           return Gdiplus::Color(alpha, 255, 210, 96);
    if (mood == "assustado" || mood == "scared")       return Gdiplus::Color(alpha, 145, 182, 255);
    if (mood == "apaixonado" || mood == "flirty")      return Gdiplus::Color(alpha, 255, 110, 199);
    if (mood == "desconfiado" || mood == "suspicious") return Gdiplus::Color(alpha, 196, 148, 255);
    return Gdiplus::Color(alpha, 0, 236, 255);
}

void add_round_rect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = std::min({r * 2.0f, w, h});
    if (d <= 1.0f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void fill_round_rect(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& fill) {
    Gdiplus::GraphicsPath p;
    add_round_rect(p, x, y, w, h, r);
    Gdiplus::SolidBrush br(fill);
    g.FillPath(&br, &p);
}

void stroke_round_rect(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& col, float width) {
    Gdiplus::GraphicsPath p;
    add_round_rect(p, x, y, w, h, r);
    Gdiplus::Pen pen(col, width);
    g.DrawPath(&pen, &p);
}

void draw_shadow_text(
    Gdiplus::Graphics& g,
    const std::wstring& txt,
    const Gdiplus::Font& font,
    const Gdiplus::RectF& box,
    const Gdiplus::StringFormat& fmt,
    const Gdiplus::Color& color
) {
    if (txt.empty()) return;
    Gdiplus::RectF sh = box;
    sh.X += 1.2f;
    sh.Y += 1.4f;
    Gdiplus::SolidBrush sb(Gdiplus::Color(190, 0, 0, 0));
    g.DrawString(txt.c_str(), -1, &font, sh, &fmt, &sb);
    Gdiplus::SolidBrush fb(color);
    g.DrawString(txt.c_str(), -1, &font, box, &fmt, &fb);
}

LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

HWND find_game_window() {
    BestWinSearch s{};
    s.pid = GetCurrentProcessId();
    EnumWindows(enum_game_win_cb, reinterpret_cast<LPARAM>(&s));
    return s.best;
}

bool is_game_window_focused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

Win32GdiOverlay::~Win32GdiOverlay() {
    stop();
}

void Win32GdiOverlay::start(const HudOverlay* source) {
    if (running_.exchange(true)) return;
    source_ = source;
    stop_flag_.store(false, std::memory_order_relaxed);
    worker_ = std::thread(&Win32GdiOverlay::thread_main, this);
}

void Win32GdiOverlay::stop() {
    if (!running_.exchange(false)) return;
    stop_flag_.store(true, std::memory_order_relaxed);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void Win32GdiOverlay::thread_main() {
    Gdiplus::GdiplusStartupInput gpIn{};
    ULONG_PTR gpToken = 0;
    if (Gdiplus::GdiplusStartup(&gpToken, &gpIn, nullptr) != Gdiplus::Ok) {
        return;
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = overlay_wnd_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = kOverlayClassName;
    RegisterClassExW(&wc);

    HWND overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClassName,
        L"",
        WS_POPUP,
        0, 0, 1280, 720,
        nullptr, nullptr, hInst, nullptr
    );
    if (!overlay) {
        UnregisterClassW(kOverlayClassName, hInst);
        Gdiplus::GdiplusShutdown(gpToken);
        return;
    }

    HDC screenDC = GetDC(nullptr);
    HDC memDC = CreateCompatibleDC(screenDC);
    HBITMAP dib = nullptr;
    void* bits = nullptr;
    int bmp_w = 0;
    int bmp_h = 0;
    bool cleared_once = true;

    auto ensure_dib = [&](int w, int h) -> bool {
        if (w <= 0 || h <= 0) return false;
        if (dib && bmp_w == w && bmp_h == h) return true;
        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
            bits = nullptr;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) return false;
        SelectObject(memDC, dib);
        bmp_w = w;
        bmp_h = h;
        return true;
    };

    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font fontHead(&ff, 14.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font fontSub(&ff, 18.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font fontSmall(&ff, 13.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmtLeft;
    fmtLeft.SetAlignment(Gdiplus::StringAlignmentNear);
    fmtLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::StringFormat fmtCenter;
    fmtCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmtCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    while (!stop_flag_.load(std::memory_order_relaxed)) {
        MSG msg;
        while (PeekMessageW(&msg, overlay, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        HWND game = find_game_window();
        if (!game || !source_) {
            if (IsWindowVisible(overlay)) ShowWindow(overlay, SW_HIDE);
            Sleep(120);
            continue;
        }

        RECT crc{};
        if (!GetClientRect(game, &crc)) {
            Sleep(80);
            continue;
        }
        POINT tl{crc.left, crc.top};
        ClientToScreen(game, &tl);
        const int cw = crc.right - crc.left;
        const int ch = crc.bottom - crc.top;
        if (cw < 320 || ch < 240) {
            if (IsWindowVisible(overlay)) ShowWindow(overlay, SW_HIDE);
            Sleep(80);
            continue;
        }

        const uint64_t now_ms = GetTickCount64();
        HudSnapshot s = source_->snapshot();
        const bool show = should_display_hud(s.gate, s, now_ms);

        if (!show) {
            if (!cleared_once && ensure_dib(cw, ch)) {
                std::memset(bits, 0, static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u);
                POINT ptDst{tl.x, tl.y};
                SIZE szDst{cw, ch};
                POINT ptSrc{0, 0};
                BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                UpdateLayeredWindow(overlay, screenDC, &ptDst, &szDst, memDC, &ptSrc, 0, &bf, ULW_ALPHA);
                cleared_once = true;
            }
            if (IsWindowVisible(overlay)) ShowWindow(overlay, SW_HIDE);
            Sleep(45);
            continue;
        }

        if (!IsWindowVisible(overlay)) {
            ShowWindow(overlay, SW_SHOWNOACTIVATE);
        }
        if (!ensure_dib(cw, ch)) {
            Sleep(50);
            continue;
        }

        std::memset(bits, 0, static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u);
        cleared_once = false;

        {
            Gdiplus::Graphics g(memDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            const bool sub_active = (!s.subtitle.empty() && now_ms < s.subtitle_until_ms);
            const bool toast_active = (!s.toast_text.empty() && now_ms < s.toast_until_ms);
            const float max_bar_w = static_cast<float>(std::min(820, cw - 60));

            // 1. Optional GDI+ Fallback Menu or Quick Text Chat (ONLY active when Luau scripts are inactive)
            if (s.fallback_menu_open || s.fallback_typing_open) {
                const float card_w = static_cast<float>(std::min(560, cw - 60));
                const float row_h = 28.0f;
                const int item_count = s.fallback_typing_open ? 6 : 5;
                const float card_h = 54.0f + static_cast<float>(item_count) * row_h + 26.0f;
                const float card_x = (static_cast<float>(cw) - card_w) * 0.5f;
                const float card_y = static_cast<float>(ch) - card_h - 140.0f;

                fill_round_rect(g, card_x, card_y, card_w, card_h, 14.0f, Gdiplus::Color(225, 11, 14, 24));
                stroke_round_rect(g, card_x, card_y, card_w, card_h, 14.0f, Gdiplus::Color(210, 0, 236, 255), 1.4f);

                std::wstring title = s.fallback_typing_open
                    ? L"CHAT RÁPIDO (FALLBACK)  •  Setas + Enter"
                    : L"LEONIDA ALIVE MENU (FALLBACK)  •  Setas + Enter";
                draw_shadow_text(g, title, fontHead, Gdiplus::RectF(card_x + 16.0f, card_y + 12.0f, card_w - 32.0f, 24.0f), fmtLeft, Gdiplus::Color(255, 0, 236, 255));

                for (int i = 0; i < item_count; ++i) {
                    const float ry = card_y + 44.0f + static_cast<float>(i) * row_h;
                    const bool sel = (i == s.fallback_cursor);
                    if (sel) {
                        fill_round_rect(g, card_x + 10.0f, ry, card_w - 20.0f, row_h - 3.0f, 7.0f, Gdiplus::Color(150, 0, 175, 220));
                    }
                    std::wstring row_txt;
                    if (s.fallback_typing_open) {
                        static constexpr const wchar_t* kPhrases[6] = {
                            L"1. E aí, tudo tranquilo por aqui?",
                            L"2. Que lugar maneiro! Qual é a boa hoje?",
                            L"3. Ei, tá a fim de dar um rolê comigo?",
                            L"4. Entra no carro, bora sair daqui!",
                            L"5. Fica na boa, não quero confusão.",
                            L"6. Já ouviu alguma fofoca quente hoje?"
                        };
                        row_txt = kPhrases[i];
                    } else {
                        char buf[160]{};
                        if (i == 0) std::snprintf(buf, sizeof(buf), "Conversas 3D na Rua: %s", s.fallback_ambient_voice ? "ATIVO" : "SILENCIADO");
                        else if (i == 1) std::snprintf(buf, sizeof(buf), "Visão Multimodal IA (Câmera): %s", s.fallback_vision ? "ATIVA" : "DESLIGADA");
                        else if (i == 2) std::snprintf(buf, sizeof(buf), "Densidade Social da Cidade: %d%%", s.fallback_density);
                        else if (i == 3) std::snprintf(buf, sizeof(buf), "Testar Microfone (Numpad 2)");
                        else std::snprintf(buf, sizeof(buf), "Fechar Menu (Numpad 3 / ESC)");
                        row_txt = utf8_to_wide(buf);
                    }
                    draw_shadow_text(g, row_txt, fontSmall, Gdiplus::RectF(card_x + 20.0f, ry, card_w - 40.0f, row_h - 3.0f), fmtLeft,
                        sel ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(235, 220, 228, 240));
                }
                std::wstring hint = s.fallback_typing_open ? L"Numpad / ou ESC para fechar" : L"Setas ↑↓ Navegar  •  ←→/Enter Alterar  •  Numpad 3 Fechar";
                draw_shadow_text(g, hint, fontSmall, Gdiplus::RectF(card_x + 16.0f, card_y + card_h - 24.0f, card_w - 32.0f, 18.0f), fmtCenter, Gdiplus::Color(200, 170, 186, 208));
            }

            // 2. Single Minimalist Bottom-Center Status & Subtitle Bar (ZERO duplicate top pill!)
            const bool has_bar_content = (s.phase != "idle") || sub_active || toast_active;
            if (has_bar_content) {
                Gdiplus::Color dot_col(255, 0, 236, 255);
                Gdiplus::Color border_col(165, 0, 236, 255);
                std::string label;
                if (s.phase == "recording") {
                    dot_col = Gdiplus::Color(255, 255, 76, 136);
                    border_col = Gdiplus::Color(220, 255, 76, 136);
                    char tb[64];
                    std::snprintf(tb, sizeof(tb), "OUVINDO %.1fs", s.duration_sec);
                    label = tb;
                } else if (s.phase == "transcribing") {
                    dot_col = Gdiplus::Color(255, 255, 198, 72);
                    border_col = Gdiplus::Color(200, 255, 198, 72);
                    label = "TRANSCREVENDO...";
                } else if (s.phase == "thinking") {
                    dot_col = Gdiplus::Color(255, 188, 128, 255);
                    border_col = Gdiplus::Color(200, 188, 128, 255);
                    uint64_t elapsed = (s.phase_started_ms > 0 && now_ms >= s.phase_started_ms) ? (now_ms - s.phase_started_ms) : 0;
                    char tb[64];
                    std::snprintf(tb, sizeof(tb), "PENSANDO %llums", static_cast<unsigned long long>(elapsed));
                    label = tb;
                } else if (s.phase == "speaking") {
                    dot_col = mood_accent_color(s.mood);
                    border_col = mood_accent_color(s.mood, 200);
                    label = "FALANDO";
                } else if (s.phase == "ambient") {
                    dot_col = Gdiplus::Color(255, 118, 214, 255);
                    border_col = Gdiplus::Color(150, 118, 214, 255);
                    label = "NA RUA";
                } else if (s.phase == "error") {
                    dot_col = Gdiplus::Color(255, 255, 92, 92);
                    border_col = Gdiplus::Color(215, 255, 92, 92);
                    label = "AVISO";
                } else {
                    dot_col = mood_accent_color(s.mood);
                    border_col = mood_accent_color(s.mood, 175);
                    label = "RESPOSTA";
                }

                std::string speaker = !s.target_name.empty() ? s.target_name : (s.focused.valid ? s.focused.name : "Cidadão");
                std::string gen_b = gender_badge_ptbr(!s.target_gender.empty() ? s.target_gender : s.focused.gender);
                std::string header = label + "  •  " + speaker;
                if (!gen_b.empty()) header += " (" + gen_b + ")";
                if (!s.mood.empty() && s.mood != "neutro") header += " [" + s.mood + "]";
                if (s.latency_ms > 0 && (s.phase == "speaking" || s.phase == "idle")) {
                    header += " · " + std::to_string(s.latency_ms) + "ms";
                }

                std::string body_src;
                if (sub_active || (s.phase == "speaking" && !s.subtitle.empty())) {
                    body_src = s.subtitle;
                } else if (!s.transcript.empty() && (s.phase == "transcribing" || s.phase == "thinking")) {
                    body_src = "\"" + s.transcript + "\"";
                }
                auto body_lines = wrap_subtitle_lines(body_src, 72, 2);

                std::string toast_line;
                if (toast_active) {
                    toast_line = s.toast_text;
                    if (toast_line.size() > 86) toast_line = toast_line.substr(0, 83) + "...";
                }

                float bar_h = 38.0f;
                if (!body_lines.empty()) bar_h += static_cast<float>(body_lines.size()) * 23.0f + 4.0f;
                if (!toast_line.empty()) bar_h += 20.0f;

                const float bar_x = (static_cast<float>(cw) - max_bar_w) * 0.5f;
                const float bar_y = static_cast<float>(ch) - bar_h - 32.0f;

                fill_round_rect(g, bar_x, bar_y, max_bar_w, bar_h, 12.0f, Gdiplus::Color(204, 10, 12, 20));
                stroke_round_rect(g, bar_x, bar_y, max_bar_w, bar_h, 12.0f, border_col, 1.3f);

                // Phase dot
                Gdiplus::SolidBrush db(dot_col);
                g.FillEllipse(&db, bar_x + 15.0f, bar_y + 13.0f, 10.0f, 10.0f);

                // Header text
                float hdr_w = max_bar_w - 42.0f;
                if (s.phase == "recording") hdr_w -= 115.0f;
                draw_shadow_text(g, utf8_to_wide(header), fontHead, Gdiplus::RectF(bar_x + 32.0f, bar_y + 6.0f, hdr_w, 24.0f), fmtLeft, Gdiplus::Color(245, 242, 246, 255));

                // Compact inline VU bar while holding PTT
                if (s.phase == "recording") {
                    const float vu_w = 96.0f;
                    const float vu_h = 8.0f;
                    const float vu_x = bar_x + max_bar_w - vu_w - 16.0f;
                    const float vu_y = bar_y + 14.0f;
                    fill_round_rect(g, vu_x, vu_y, vu_w, vu_h, 4.0f, Gdiplus::Color(155, 34, 42, 62));
                    float fill_w = std::max(8.0f, std::min(1.0f, s.vu_level * 3.8f) * vu_w);
                    fill_round_rect(g, vu_x, vu_y, fill_w, vu_h, 4.0f, Gdiplus::Color(255, 255, 76, 136));
                }

                // Body subtitle / transcript lines
                float cy = bar_y + 33.0f;
                for (const auto& line : body_lines) {
                    draw_shadow_text(g, utf8_to_wide(line), fontSub, Gdiplus::RectF(bar_x + 18.0f, cy, max_bar_w - 36.0f, 22.0f), fmtCenter, Gdiplus::Color(255, 252, 254, 255));
                    cy += 23.0f;
                }

                // Discrete toast / TTS diagnostic footer
                if (!toast_line.empty()) {
                    draw_shadow_text(g, utf8_to_wide(toast_line), fontSmall, Gdiplus::RectF(bar_x + 18.0f, cy + 1.0f, max_bar_w - 36.0f, 18.0f), fmtCenter, Gdiplus::Color(245, 255, 175, 128));
                }
            }
        }

        POINT ptDst{tl.x, tl.y};
        SIZE szDst{cw, ch};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(overlay, screenDC, &ptDst, &szDst, memDC, &ptSrc, 0, &bf, ULW_ALPHA);

        Sleep(33);
    }

    if (dib) DeleteObject(dib);
    DeleteDC(memDC);
    ReleaseDC(nullptr, screenDC);
    DestroyWindow(overlay);
    UnregisterClassW(kOverlayClassName, hInst);
    Gdiplus::GdiplusShutdown(gpToken);
}

} // namespace leonida::hud
