#include "lipsync.h"
#include <algorithm>
#include <cmath>

namespace leonida::audio {

void LipSyncAnalyzer::feed_pcm16(const int16_t* samples, size_t count, uint32_t npc_handle, uint16_t emotion_id) {
    if (!samples || count == 0) return;

    double sum_sq = 0.0;
    size_t zcr = 0;
    int16_t prev = samples[0];
    for (size_t i = 0; i < count; ++i) {
        double s = static_cast<double>(samples[i]) / 32768.0;
        sum_sq += s * s;
        if ((prev < 0 && samples[i] >= 0) || (prev >= 0 && samples[i] < 0)) {
            ++zcr;
        }
        prev = samples[i];
    }

    float rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(count)));
    float target = std::clamp(rms * 4.2f, 0.0f, 1.0f);

    // Fast attack, smooth release
    float cur = mouth_.load(std::memory_order_relaxed);
    float next = (target > cur) ? (cur * 0.25f + target * 0.75f) : (cur * 0.65f + target * 0.35f);
    mouth_.store(next, std::memory_order_relaxed);

    float zcr_ratio = static_cast<float>(zcr) / static_cast<float>(count);
    Viseme v = Viseme::SIL;
    if (next >= 0.06f) {
        if (zcr_ratio > 0.24f) v = Viseme::FV;
        else if (zcr_ratio > 0.14f) v = Viseme::EE;
        else if (next > 0.45f) v = Viseme::AA;
        else v = Viseme::OO;
    }

    viseme_.store(static_cast<uint8_t>(v), std::memory_order_relaxed);
    emotion_.store(emotion_id, std::memory_order_relaxed);
    npc_handle_.store(npc_handle, std::memory_order_relaxed);
}

void LipSyncAnalyzer::decay_tick(float dt_sec) {
    float cur = mouth_.load(std::memory_order_relaxed);
    if (cur <= 0.005f) {
        mouth_.store(0.0f, std::memory_order_relaxed);
        viseme_.store(static_cast<uint8_t>(Viseme::SIL), std::memory_order_relaxed);
        return;
    }
    float factor = std::clamp(1.0f - dt_sec * 11.0f, 0.0f, 1.0f);
    mouth_.store(cur * factor, std::memory_order_relaxed);
}

LipSyncState LipSyncAnalyzer::snapshot() const {
    LipSyncState s;
    s.mouth_open = mouth_.load(std::memory_order_relaxed);
    s.viseme = static_cast<Viseme>(viseme_.load(std::memory_order_relaxed));
    s.emotion_id = emotion_.load(std::memory_order_relaxed);
    s.active_npc_handle = npc_handle_.load(std::memory_order_relaxed);
    return s;
}

void LipSyncAnalyzer::reset() {
    mouth_.store(0.0f, std::memory_order_relaxed);
    viseme_.store(static_cast<uint8_t>(Viseme::SIL), std::memory_order_relaxed);
    npc_handle_.store(0, std::memory_order_relaxed);
}

} // namespace leonida::audio
