#pragma once
#include "lipsync.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace leonida::audio {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct SpatialMixParams {
    float left_gain = 1.0f;
    float right_gain = 1.0f;
    float lowpass_alpha = 1.0f; // 1.0 = open, < 0.45 = muffled behind wall
};

// Pure math helper (tested independently in unit tests)
SpatialMixParams compute_spatial_gains(
    const Vec3& listener,
    float listener_heading_deg,
    const Vec3& speaker,
    bool occluded,
    float master_volume,
    bool spatial_enabled
);

// Low-latency WinMM stereo 24kHz PCM player with 3D panning, distance falloff, occlusion filter, and Lip-Sync feed.
class SpatialAudioEngine {
public:
    explicit SpatialAudioEngine(LipSyncAnalyzer& lipsync);
    ~SpatialAudioEngine();

    bool init();
    void shutdown();

    void set_spatial_state(const Vec3& listener, float heading_deg, const Vec3& speaker, bool occluded);
    void set_master_volume(float vol);
    void set_spatial_enabled(bool enabled);

    void enqueue_pcm24k_mono(const int16_t* samples, size_t count, uint32_t npc_handle, uint16_t emotion_id, bool cancel_prev);
    void cancel_all();
    bool is_playing() const;

private:
    void drain_finished_locked();

    LipSyncAnalyzer& lipsync_;
    void* wave_out_ = nullptr; // HWAVEOUT
    std::mutex mu_;
    Vec3 listener_{};
    float heading_deg_ = 0.0f;
    Vec3 speaker_{};
    bool occluded_ = false;
    std::atomic<float> master_vol_{1.0f};
    std::atomic<bool> spatial_enabled_{true};
    std::atomic<uint32_t> active_buffers_{0};
    float lp_prev_ = 0.0f;
};

} // namespace leonida::audio
