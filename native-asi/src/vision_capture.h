#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace leonida::vision {

// Pure helper: encodes arbitrary binary bytes to standard base64.
std::string base64_encode(const uint8_t* data, size_t len);

// Async lightweight screen capture (384x216 JPEG <= ~20 KB) offloaded off GTA VI's main fiber.
class VisionCapture {
public:
    void capture_async(HWND game_hwnd, std::function<void(std::string b64_jpeg, int width, int height)> on_done);

private:
    std::atomic<bool> in_flight_{false};
    std::atomic<uint64_t> last_capture_ms_{0};
};

}  // namespace leonida::vision
