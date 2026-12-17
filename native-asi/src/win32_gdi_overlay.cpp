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

constexpr wchar_t kOverlayClassName[] = L"LeonidaAliveGdiOverlayV12";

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
    if (mood == "irritado" || mood == "angry")      return Gdiplus::Color(alpha, 255, 92, 98);
    if (mood == "alegre" || mood == "happy")        return Gdiplus::Color(alpha, 255, 210, 96);
    if (mood == "assustado" || mood == "scared")    return Gdiplus::Color(alpha, 145, 182, 255);
    if (mood == "apaixonado" || mood == "flirty")   return Gdiplus::Color(alpha, 255, 110, 199);
    if (mood == "desconfiado" || mood == "suspicious") return Gdiplus::Color(alpha, 196, 148, 255);
    return Gdiplus::Color(alpha, 0, 236, 255); // Vice cyan default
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
    sh.X += 1.3f;
    sh.Y += 1.5f;
    Gdiplus::SolidBrush sb(Gdiplus::Color(185, 0, 0, 0));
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
    static HWND cached = nullptr;
    static uint64_t last_scan_ms = 0;
    uint64_t t = GetTickCount64();
    if (cached && IsWindow(cached) && IsWindowVisible(cached) && !IsIconic(cached) && (t - last_scan_ms < 2000)) {
        return cached;
    }
    last_scan_ms = t;
    BestWinSearch s{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(enum_game_win_cb, reinterpret_cast<LPARAM>(&s));
    cached = s.best;
    return cached;
}

bool is_game_window_focused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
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
    stop_flag_.store(true, std::memory_order_relaxed);
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_relaxed);
}

void Win32GdiOverlay::thread_main() {
    Gdiplus::GdiplusStartupInput gdip_in;
    ULONG_PTR gdip_token = 0;
    if (Gdiplus::GdiplusStartup(&gdip_token, &gdip_in, nullptr) != Gdiplus::Ok) {
        running_.store(false, std::memory_order_relaxed);
        return;
    }

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = overlay_wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = kOverlayClassName;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClassName,
        L"LeonidaAliveHUD",
        WS_POPUP,
        0, 0, 16, 16,
        nullptr, nullptr, hinst, nullptr
    );
    if (!hwnd) {
        Gdiplus::GdiplusShutdown(gdip_token);
        running_.store(false, std::memory_order_relaxed);
        return;
    }

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP dib = nullptr;
    void* dib_bits = nullptr;
    int surf_w = 0;
    int surf_h = 0;
    bool visible = false;

    auto ensure_surface = [&](int w, int h) -> bool {
        if (w <= 0 || h <= 0) return false;
        if (dib && w == surf_w && h == surf_h) return true;
        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
            dib_bits = nullptr;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
        if (!dib || !dib_bits) return false;
        SelectObject(mem_dc, dib);
        surf_w = w;
        surf_h = h;
        return true;
    };

    Gdiplus::FontFamily fam_ui(L"Segoe UI");
    const Gdiplus::FontFamily* fam = fam_ui.IsAvailable() ? &fam_ui : Gdiplus::FontFamily::GenericSansSerif();

    while (!stop_flag_.load(std::memory_order_relaxed)) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        HWND game_hwnd = find_game_window();
        bool focused = is_game_window_focused();
        HudSnapshot s = source_ ? source_->snapshot() : HudSnapshot{};

        const bool show_target_preview = (s.phase == "idle" && s.focused.valid && s.focused.distance <= 9.5f);
        const bool show_connecting = (s.phase == "idle" && !s.daemon_connected);
        const bool active_phase = (s.phase != "idle");
        const bool should_show = (game_hwnd != nullptr && focused && (active_phase || show_target_preview || show_connecting));

        if (!should_show) {
            if (visible) {
                ShowWindow(hwnd, SW_HIDE);
                visible = false;
            }
            Sleep(45);
            continue;
        }

        RECT crc{};
        if (!GetClientRect(game_hwnd, &crc)) {
            Sleep(45);
            continue;
        }
        POINT pt_tl{crc.left, crc.top};
        ClientToScreen(game_hwnd, &pt_tl);
        int cw = crc.right - crc.left;
        int ch = crc.bottom - crc.top;
        if (cw < 320 || ch < 240 || !ensure_surface(cw, ch)) {
            Sleep(45);
            continue;
        }

        std::memset(dib_bits, 0, static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4);
        Gdiplus::Bitmap bmp(cw, ch, cw * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(dib_bits));
        {
            Gdiplus::Graphics g(&bmp);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            const float scale = std::clamp(static_cast<float>(ch) / 1080.0f, 0.72f, 2.2f);
            Gdiplus::Font f_pill(fam, 14.5f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::Font f_meta(fam, 12.0f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::Font f_sub(fam, 20.5f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

            Gdiplus::StringFormat fmt_left;
            fmt_left.SetAlignment(Gdiplus::StringAlignmentNear);
            fmt_left.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            fmt_left.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

            Gdiplus::StringFormat fmt_center;
            fmt_center.SetAlignment(Gdiplus::StringAlignmentCenter);
            fmt_center.SetLineAlignment(Gdiplus::StringAlignmentCenter);

            const uint64_t t_ms = GetTickCount64();
            const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(t_ms % 1000) / 1000.0f * 6.2831853f);

            // Resolve display name + gender + role consistently
            std::string who = !s.target_name.empty() ? s.target_name : (s.focused.valid ? s.focused.name : "Cidadão Próximo");
            std::string g_str = !s.target_gender.empty() ? s.target_gender : (s.focused.valid ? s.focused.gender : "");
            std::string r_str = !s.target_role.empty() ? s.target_role : (s.focused.valid ? s.focused.role_ptbr : "");
            std::string g_pt = gender_badge_ptbr(g_str);

            std::string who_full = who;
            if (!g_pt.empty() && !r_str.empty() && r_str != "Morador" && r_str != "Moradora") {
                who_full += " (" + g_pt + " · " + r_str + ")";
            } else if (!g_pt.empty()) {
                who_full += " (" + g_pt + ")";
            }

            // ------------------------------------------------------------------
            // 1. TOP PILL: Target Preview / PTT VU Meter / Transcribing / Thinking / Speaking / Error
            // ------------------------------------------------------------------
            std::string top_text;
            Gdiplus::Color top_accent(255, 0, 236, 255);
            bool draw_vu = false;
            bool pulse_dot = false;

            if (show_connecting) {
                top_accent = Gdiplus::Color(255, 255, 190, 70);
                top_text = "Leonida Alive · Conectando ao motor de IA...";
                pulse_dot = true;
            } else if (show_target_preview) {
                top_accent = Gdiplus::Color(220, 0, 236, 255);
                char buf[256];
                std::snprintf(buf, sizeof(buf), "[Num 2] Falar com %s · %.1fm", who_full.c_str(), s.focused.distance);
                top_text = buf;
            } else if (s.phase == "recording") {
                top_accent = Gdiplus::Color(255, 255, 42, 133); // Vice neon magenta
                float dur = s.duration_sec > 0.0f ? s.duration_sec : static_cast<float>(t_ms - s.phase_started_ms) / 1000.0f;
                char buf[256];
                std::snprintf(buf, sizeof(buf), "GRAVANDO %.1fs  ·  %s", dur, who_full.c_str());
                top_text = buf;
                draw_vu = true;
                pulse_dot = true;
            } else if (s.phase == "transcribing") {
                top_accent = Gdiplus::Color(255, 0, 236, 255);
                top_text = "TRANSCREVENDO VOZ  ·  " + who_full;
                pulse_dot = true;
            } else if (s.phase == "thinking") {
                top_accent = Gdiplus::Color(255, 186, 104, 255);
                uint64_t elapsed = (s.phase_started_ms > 0 && t_ms >= s.phase_started_ms) ? (t_ms - s.phase_started_ms) : 0;
                const char* dots = ((t_ms / 320) % 4 == 0) ? "" : ((t_ms / 320) % 4 == 1) ? "." : ((t_ms / 320) % 4 == 2) ? ".." : "...";
                char buf[256];
                std::snprintf(buf, sizeof(buf), "%s PENSANDO%s  (%llums)", who_full.c_str(), dots, static_cast<unsigned long long>(elapsed));
                top_text = buf;
                pulse_dot = true;
            } else if (s.phase == "speaking") {
                top_accent = Gdiplus::Color(255, 46, 230, 148);
                char buf[280];
                if (s.latency_ms > 0 && !s.provider.empty()) {
                    std::snprintf(buf, sizeof(buf), "%s FALANDO  ·  %dms  ·  %s", who_full.c_str(), s.latency_ms, s.provider.c_str());
                } else {
                    std::snprintf(buf, sizeof(buf), "%s FALANDO", who_full.c_str());
                }
                top_text = buf;
                pulse_dot = true;
            } else if (s.phase == "ambient") {
                top_accent = Gdiplus::Color(235, 92, 206, 255);
                top_text = "CONVERSA DE RUA 3D  ·  " + who;
            } else if (s.phase == "error") {
                top_accent = Gdiplus::Color(255, 255, 86, 86);
                top_text = "ALERTA IA/TTS  ·  " + (s.error_text.empty() ? "Verifique chave/provedor" : s.error_text);
            }

            if (!top_text.empty()) {
                std::wstring wtop = utf8_to_wide(top_text);
                Gdiplus::RectF measured{};
                g.MeasureString(wtop.c_str(), -1, &f_pill, Gdiplus::PointF(0, 0), &measured);

                float pill_w = std::clamp(measured.Width + 68.0f * scale, 290.0f * scale, static_cast<float>(cw) * 0.72f);
                float pill_h = (draw_vu ? 54.0f : 38.0f) * scale;
                float px = (static_cast<float>(cw) - pill_w) * 0.5f;
                float py = 36.0f * scale;
                float rad = 18.0f * scale;

                // Soft outer drop shadow + dark Vice glass background
                fill_round_rect(g, px - 2.0f * scale, py + 3.0f * scale, pill_w + 4.0f * scale, pill_h + 2.0f * scale, rad + 2.0f, Gdiplus::Color(90, 0, 0, 0));
                BYTE bg_a = show_target_preview ? 196 : 234;
                fill_round_rect(g, px, py, pill_w, pill_h, rad, Gdiplus::Color(bg_a, 11, 13, 22));
                stroke_round_rect(g, px, py, pill_w, pill_h, rad, Gdiplus::Color(show_target_preview ? 130 : 215, top_accent.GetR(), top_accent.GetG(), top_accent.GetB()), 1.6f * scale);

                // Status indicator dot
                float dot_d = 10.0f * scale;
                float dot_x = px + 18.0f * scale;
                float dot_y = py + (draw_vu ? 13.0f * scale : (pill_h - dot_d) * 0.5f);
                BYTE dot_a = static_cast<BYTE>(std::clamp((pulse_dot ? pulse : 0.95f) * 255.0f, 70.0f, 255.0f));
                Gdiplus::SolidBrush dot_br(Gdiplus::Color(dot_a, top_accent.GetR(), top_accent.GetG(), top_accent.GetB()));
                g.FillEllipse(&dot_br, dot_x, dot_y, dot_d, dot_d);

                Gdiplus::RectF tbox(
                    dot_x + dot_d + 10.0f * scale,
                    py + (draw_vu ? 4.0f * scale : 0.0f),
                    pill_w - 48.0f * scale,
                    draw_vu ? 28.0f * scale : pill_h
                );
                draw_shadow_text(g, wtop, f_pill, tbox, fmt_left, Gdiplus::Color(248, 246, 249, 255));

                // Live VU Meter Bar while holding PTT (Numpad 2)
                if (draw_vu) {
                    float bar_x = px + 18.0f * scale;
                    float bar_y = py + pill_h - 14.0f * scale;
                    float bar_w = pill_w - 36.0f * scale;
                    float bar_h = 6.5f * scale;
                    fill_round_rect(g, bar_x, bar_y, bar_w, bar_h, 3.2f * scale, Gdiplus::Color(190, 32, 36, 54));

                    float vu = std::clamp(s.vu_level * 3.2f, 0.04f, 1.0f);
                    float fill_w = std::max(8.0f * scale, bar_w * vu);
                    Gdiplus::LinearGradientBrush vu_grad(
                        Gdiplus::PointF(bar_x, bar_y),
                        Gdiplus::PointF(bar_x + bar_w, bar_y),
                        Gdiplus::Color(250, 0, 240, 255),
                        Gdiplus::Color(255, 255, 42, 133)
                    );
                    Gdiplus::GraphicsPath vp;
                    add_round_rect(vp, bar_x, bar_y, fill_w, bar_h, 3.2f * scale);
                    g.FillPath(&vu_grad, &vp);
                }
            }

            // ------------------------------------------------------------------
            // 2. BOTTOM SUBTITLE CARD: Crisp 2-3 Line Wrapped NPC Speech / Transcript
            // ------------------------------------------------------------------
            std::string body_line;
            bool is_player_transcript = false;
            if (!s.subtitle.empty()) {
                body_line = s.subtitle;
            } else if ((s.phase == "thinking" || s.phase == "transcribing") && !s.transcript.empty()) {
                body_line = "Você: \"" + s.transcript + "\"";
                is_player_transcript = true;
            }

            if (!body_line.empty()) {
                auto lines = wrap_subtitle_lines(body_line, 66, 3);
                if (!lines.empty()) {
                    float max_line_w = 240.0f * scale;
                    std::vector<std::wstring> wlines;
                    wlines.reserve(lines.size());
                    for (const auto& ln : lines) {
                        std::wstring wl = utf8_to_wide(ln);
                        Gdiplus::RectF mr{};
                        g.MeasureString(wl.c_str(), -1, &f_sub, Gdiplus::PointF(0, 0), &mr);
                        max_line_w = std::max(max_line_w, mr.Width);
                        wlines.push_back(std::move(wl));
                    }

                    std::string badge = who;
                    if (!g_pt.empty()) badge += "  ·  " + g_pt;
                    if (!s.mood.empty() && !is_player_transcript) badge += "  ·  " + s.mood;
                    for (char& c : badge) {
                        if (static_cast<unsigned char>(c) < 0x80) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    }
                    std::wstring wbadge = utf8_to_wide(badge);
                    Gdiplus::RectF mb{};
                    g.MeasureString(wbadge.c_str(), -1, &f_meta, Gdiplus::PointF(0, 0), &mb);
                    max_line_w = std::max(max_line_w, mb.Width + 24.0f * scale);

                    float line_h = 27.0f * scale;
                    float card_w = std::clamp(max_line_w + 56.0f * scale, 340.0f * scale, static_cast<float>(cw) * 0.68f);
                    float card_h = (36.0f + 12.0f) * scale + line_h * static_cast<float>(wlines.size());
                    float cx = (static_cast<float>(cw) - card_w) * 0.5f;
                    float cy = static_cast<float>(ch) - card_h - 68.0f * scale;
                    float crad = 14.0f * scale;

                    Gdiplus::Color mcol = mood_accent_color(s.mood);

                    fill_round_rect(g, cx - 3.0f * scale, cy + 4.0f * scale, card_w + 6.0f * scale, card_h + 2.0f * scale, crad + 2.0f, Gdiplus::Color(105, 0, 0, 0));
                    fill_round_rect(g, cx, cy, card_w, card_h, crad, Gdiplus::Color(228, 10, 12, 20));
                    stroke_round_rect(g, cx, cy, card_w, card_h, crad, Gdiplus::Color(150, mcol.GetR(), mcol.GetG(), mcol.GetB()), 1.4f * scale);

                    // Top neon accent bar
                    fill_round_rect(g, cx + card_w * 0.32f, cy + 1.0f * scale, card_w * 0.36f, 3.0f * scale, 1.5f * scale, mcol);

                    // Speaker + Gender + Mood header
                    Gdiplus::RectF hbox(cx + 16.0f * scale, cy + 8.0f * scale, card_w - 32.0f * scale, 22.0f * scale);
                    draw_shadow_text(g, wbadge, f_meta, hbox, fmt_center, mcol);

                    // Wrapped subtitle lines
                    for (size_t i = 0; i < wlines.size(); ++i) {
                        Gdiplus::RectF lbox(
                            cx + 18.0f * scale,
                            cy + 33.0f * scale + line_h * static_cast<float>(i),
                            card_w - 36.0f * scale,
                            line_h
                        );
                        draw_shadow_text(g, wlines[i], f_sub, lbox, fmt_center,
                            is_player_transcript ? Gdiplus::Color(235, 195, 235, 255) : Gdiplus::Color(252, 246, 248, 252));
                    }
                }
            }
        }

        POINT pt_src{0, 0};
        SIZE sz_wnd{cw, ch};
        BLENDFUNCTION blend{};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;

        UpdateLayeredWindow(hwnd, screen_dc, &pt_tl, &sz_wnd, mem_dc, &pt_src, 0, &blend, ULW_ALPHA);
        if (!visible) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
        SetWindowPos(hwnd, HWND_TOPMOST, pt_tl.x, pt_tl.y, cw, ch, SWP_NOACTIVATE | SWP_NOSENDCHANGING);

        Sleep(active_phase ? 30 : 75);
    }

    if (dib) DeleteObject(dib);
    if (mem_dc) DeleteDC(mem_dc);
    if (screen_dc) ReleaseDC(nullptr, screen_dc);
    DestroyWindow(hwnd);
    UnregisterClassW(kOverlayClassName, hinst);
    Gdiplus::GdiplusShutdown(gdip_token);
    running_.store(false, std::memory_order_relaxed);
}

} // namespace leonida::hud
