#pragma once
#include "hud_overlay.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <thread>

namespace leonida::hud {

// Checks if the foreground window belongs to the current GTA VI process.
bool is_game_window_focused();

// Finds the main GTA VI client HWND for the current process.
HWND find_game_window();

// Transparent Win32 GDI+ layered topmost HUD window (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE).
// Works 100% with VISE enable_overlay=false and causes zero DX12 swapchain conflicts with MenyooDX12 / ViceMon.
class Win32GdiOverlay {
public:
    ~Win32GdiOverlay();

    void start(const HudOverlay* source);
    void stop();
    bool is_running() const { return running_.load(std::memory_order_relaxed); }

private:
    void thread_main();

    const HudOverlay* source_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_flag_{false};
    std::thread worker_;
};

} // namespace leonida::hud
