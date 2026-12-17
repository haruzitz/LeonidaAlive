#pragma once
#include "../third_party/vise/vise.h"
#include <mutex>
#include <string>

namespace leonida::hud {

struct HudSnapshot {
    std::string phase = "idle"; // idle | recording | transcribing | thinking | speaking | error
    float vu_level = 0.0f;
    float duration_sec = 0.0f;
    std::string target_name;
    std::string transcript;
    std::string subtitle;
    std::string mood;
    std::string provider;
    int latency_ms = 0;
    std::string error_text;
    bool daemon_connected = false;
};

class HudOverlay {
public:
    void update_from_json(const std::string& json_str, bool daemon_connected);
    void set_local_recording(const std::string& target_name);
    void set_daemon_status(bool connected);
    void render(const vise_draw_api_v1* draw) const;

private:
    mutable std::mutex mu_;
    HudSnapshot state_;
};

} // namespace leonida::hud
