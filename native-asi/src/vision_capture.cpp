#include "vision_capture.h"
#include "logger.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <thread>
#include <vector>

#pragma comment(lib, "gdiplus.lib")

namespace leonida::vision {

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!data || len == 0) return {};
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) b |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) b |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(b >> 18) & 0x3F]);
        out.push_back(kB64[(b >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kB64[(b >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kB64[b & 0x3F] : '=');
    }
    return out;
}

namespace {

bool get_jpeg_clsid(CLSID* out_clsid) {
    UINT num = 0, size = 0;
    if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0) return false;
    std::vector<uint8_t> buf(size);
    auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, encoders) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(encoders[i].MimeType, L"image/jpeg") == 0) {
            *out_clsid = encoders[i].Clsid;
            return true;
        }
    }
    return false;
}

bool capture_hwnd_to_jpeg(HWND hwnd, int target_w, int target_h, std::string& out_b64) {
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) return false;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    int src_w = rc.right - rc.left;
    int src_h = rc.bottom - rc.top;
    if (src_w < 64 || src_h < 64) return false;

    HDC hdc_win = GetDC(hwnd);
    if (!hdc_win) return false;

    HDC hdc_mem = CreateCompatibleDC(hdc_win);
    HBITMAP hbmp_src = CreateCompatibleBitmap(hdc_win, src_w, src_h);
    if (!hdc_mem || !hbmp_src) {
        if (hbmp_src) DeleteObject(hbmp_src);
        if (hdc_mem) DeleteDC(hdc_mem);
        ReleaseDC(hwnd, hdc_win);
        return false;
    }

    HGDIOBJ old_bmp = SelectObject(hdc_mem, hbmp_src);
    BOOL ok = PrintWindow(hwnd, hdc_mem, 0x00000003 /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */);
    if (!ok) {
        ok = BitBlt(hdc_mem, 0, 0, src_w, src_h, hdc_win, 0, 0, SRCCOPY);
    }
    SelectObject(hdc_mem, old_bmp);
    DeleteDC(hdc_mem);
    ReleaseDC(hwnd, hdc_win);

    if (!ok) {
        DeleteObject(hbmp_src);
        return false;
    }

    bool encoded = false;
    {
        Gdiplus::Bitmap src_bmp(hbmp_src, nullptr);
        if (src_bmp.GetLastStatus() == Gdiplus::Ok) {
            Gdiplus::Bitmap scaled(target_w, target_h, PixelFormat24bppRGB);
            Gdiplus::Graphics g(&scaled);
            g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
            g.DrawImage(&src_bmp, 0, 0, target_w, target_h);

            CLSID jpg_clsid{};
            if (get_jpeg_clsid(&jpg_clsid)) {
                ULONG quality = 65;
                Gdiplus::EncoderParameters ep{};
                ep.Count = 1;
                ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
                ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
                ep.Parameter[0].NumberOfValues = 1;
                ep.Parameter[0].Value = &quality;

                IStream* stream = nullptr;
                if (CreateStreamOnHGlobal(nullptr, TRUE, &stream) == S_OK && stream) {
                    if (scaled.Save(stream, &jpg_clsid, &ep) == Gdiplus::Ok) {
                        HGLOBAL hmem = nullptr;
                        if (GetHGlobalFromStream(stream, &hmem) == S_OK && hmem) {
                            SIZE_T sz = GlobalSize(hmem);
                            void* ptr = GlobalLock(hmem);
                            if (ptr && sz > 0 && sz <= 96 * 1024) {
                                out_b64 = base64_encode(reinterpret_cast<const uint8_t*>(ptr), static_cast<size_t>(sz));
                                encoded = !out_b64.empty();
                            }
                            if (ptr) GlobalUnlock(hmem);
                        }
                    }
                    stream->Release();
                }
            }
        }
    }

    DeleteObject(hbmp_src);
    return encoded;
}

}  // namespace

void VisionCapture::capture_async(HWND game_hwnd, std::function<void(std::string b64_jpeg, int width, int height)> on_done) {
    const uint64_t now = GetTickCount64();
    const uint64_t prev = last_capture_ms_.load(std::memory_order_relaxed);
    if (now - prev < 1500) return;
    if (in_flight_.exchange(true)) return;
    last_capture_ms_.store(now, std::memory_order_relaxed);

    std::thread([this, game_hwnd, cb = std::move(on_done)]() {
        constexpr int kW = 384;
        constexpr int kH = 216;
        std::string b64;
        bool ok = capture_hwnd_to_jpeg(game_hwnd, kW, kH, b64);
        if (ok) {
            leonida::log_line("INFO", "Vision frame captured %dx%d (%zu base64 chars)", kW, kH, b64.size());
            if (cb) cb(std::move(b64), kW, kH);
        } else {
            leonida::log_line("WARN", "Vision frame capture skipped/unavailable");
        }
        in_flight_.store(false);
    }).detach();
}

}  // namespace leonida::vision
