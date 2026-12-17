#pragma once
#include "lipsync.h"
#include <atomic>
#include <cstdint>
#include <deque>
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
    float lowpass_alpha = 1.0f;
};

struct TimedLipSlice {
    uint64_t start_sample = 0;
    uint64_t end_sample = 0;
    uint32_t npc_handle = 0;
    uint16_t emotion_id = 0;
    std::vector<int16_t> pcm;
};

SpatialMixParams compute_spatial_gains(
    const Vec3& listener,
    float listener_heading_deg,
    const Vec3& speaker,
    bool occluded,
    float master_volume,
    bool spatial_enabled
);

// Low-latency WinMM stereo 24kHz PCM player with 40ms sub-block slicing and
// hardware-cursor (waveOutGetPosition) frame-accurate Lip-Sync synchronization.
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
    void tick_playback_lipsync(float dt_sec);
    void cancel_all();
    bool is_playing() const;
    uint32_t active_speaker() const { return current_speaker_.load(std::memory_order_relaxed); }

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
    std::atomic<uint32_t> current_speaker_{0};
    float lp_prev_ = 0.0f;

    uint64_t queued_samples_total_ = 0;
    uint64_t last_applied_slice_start_ = UINT64_MAX;
    std::deque<TimedLipSlice> lip_timeline_;
};

} // namespace leonida::audio
