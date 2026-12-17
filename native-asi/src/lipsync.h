#pragma once
#include <atomic>
#include <cstdint>

namespace leonida::audio {

enum class Viseme : uint8_t {
    SIL = 0,
    AA  = 1,
    EE  = 2,
    OO  = 3,
    FV  = 4
};

struct LipSyncState {
    float mouth_open = 0.0f; // 0.0..1.0
    Viseme viseme = Viseme::SIL;
    uint16_t emotion_id = 0;
    uint32_t active_npc_handle = 0;
};

// Real-time 60Hz PCM envelope + spectral-ratio (zero-crossing rate) lip-sync extractor.
class LipSyncAnalyzer {
public:
    void feed_pcm16(const int16_t* samples, size_t count, uint32_t npc_handle, uint16_t emotion_id);
    void decay_tick(float dt_sec);
    LipSyncState snapshot() const;
    void reset();

private:
    mutable std::atomic<float> mouth_{0.0f};
    std::atomic<uint8_t> viseme_{0};
    std::atomic<uint16_t> emotion_{0};
    std::atomic<uint32_t> npc_handle_{0};
};

} // namespace leonida::audio
