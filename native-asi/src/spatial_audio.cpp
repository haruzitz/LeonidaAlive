#include "spatial_audio.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>

namespace leonida::audio {

namespace {
constexpr float kPi = 3.14159265358979323846f;

struct WaveBlock {
    WAVEHDR hdr{};
    std::vector<int16_t> stereo;
    std::atomic<uint32_t>* counter = nullptr;
    std::mutex* done_mu = nullptr;
    std::deque<WaveBlock*>* done_q = nullptr;
};

std::mutex g_done_mu;
std::deque<WaveBlock*> g_done_q;

void CALLBACK wave_out_proc(HWAVEOUT, UINT uMsg, DWORD_PTR, DWORD_PTR dwParam1, DWORD_PTR) {
    if (uMsg == WOM_DONE && dwParam1) {
        auto* hdr = reinterpret_cast<WAVEHDR*>(dwParam1);
        auto* blk = reinterpret_cast<WaveBlock*>(hdr->dwUser);
        if (blk) {
            if (blk->counter) {
                blk->counter->fetch_sub(1, std::memory_order_relaxed);
            }
            if (blk->done_mu && blk->done_q) {
                std::lock_guard<std::mutex> lk(*blk->done_mu);
                blk->done_q->push_back(blk);
            }
        }
    }
}
} // namespace

SpatialMixParams compute_spatial_gains(
    const Vec3& listener,
    float listener_heading_deg,
    const Vec3& speaker,
    bool occluded,
    float master_volume,
    bool spatial_enabled
) {
    SpatialMixParams out;
    master_volume = std::clamp(master_volume, 0.0f, 2.0f);
    if (!spatial_enabled) {
        out.left_gain = master_volume;
        out.right_gain = master_volume;
        out.lowpass_alpha = 1.0f;
        return out;
    }

    float dx = speaker.x - listener.x;
    float dy = speaker.y - listener.y;
    float dz = speaker.z - listener.z;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

    constexpr float kNear = 2.2f;
    constexpr float kFar = 35.0f;
    float atten = 1.0f;
    if (dist > kNear) {
        atten = 1.0f - std::clamp((dist - kNear) / (kFar - kNear), 0.0f, 1.0f);
        atten = atten * atten;
    }
    if (occluded) {
        atten *= 0.55f;
        out.lowpass_alpha = 0.28f;
    } else {
        out.lowpass_alpha = 1.0f;
    }

    float rad = listener_heading_deg * (kPi / 180.0f);
    float rx = std::cos(rad);
    float ry = std::sin(rad);

    float pan = 0.0f;
    if (dist > 0.25f) {
        float nx = dx / dist;
        float ny = dy / dist;
        pan = std::clamp(nx * rx + ny * ry, -1.0f, 1.0f);
    }

    float angle = (pan + 1.0f) * 0.25f * kPi;
    out.left_gain = std::cos(angle) * atten * master_volume * 1.25f;
    out.right_gain = std::sin(angle) * atten * master_volume * 1.25f;
    return out;
}

SpatialAudioEngine::SpatialAudioEngine(LipSyncAnalyzer& lipsync)
    : lipsync_(lipsync) {}

SpatialAudioEngine::~SpatialAudioEngine() {
    shutdown();
}

bool SpatialAudioEngine::init() {
    std::lock_guard<std::mutex> lk(mu_);
    if (wave_out_) return true;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 24000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 24000 * 4;

    HWAVEOUT hwo = nullptr;
    MMRESULT res = waveOutOpen(&hwo, WAVE_MAPPER, &wfx, reinterpret_cast<DWORD_PTR>(wave_out_proc), 0, CALLBACK_FUNCTION);
    if (res != MMSYSERR_NOERROR) {
        return false;
    }
    wave_out_ = hwo;
    return true;
}

void SpatialAudioEngine::drain_finished_locked() {
    std::deque<WaveBlock*> to_free;
    {
        std::lock_guard<std::mutex> dk(g_done_mu);
        to_free.swap(g_done_q);
    }
    HWAVEOUT hwo = static_cast<HWAVEOUT>(wave_out_);
    for (WaveBlock* blk : to_free) {
        if (hwo) {
            waveOutUnprepareHeader(hwo, &blk->hdr, sizeof(WAVEHDR));
        }
        delete blk;
    }
}

void SpatialAudioEngine::shutdown() {
    cancel_all();
    std::lock_guard<std::mutex> lk(mu_);
    drain_finished_locked();
    if (wave_out_) {
        waveOutClose(static_cast<HWAVEOUT>(wave_out_));
        wave_out_ = nullptr;
    }
}

void SpatialAudioEngine::set_spatial_state(const Vec3& listener, float heading_deg, const Vec3& speaker, bool occluded) {
    std::lock_guard<std::mutex> lk(mu_);
    listener_ = listener;
    heading_deg_ = heading_deg;
    speaker_ = speaker;
    occluded_ = occluded;
}

void SpatialAudioEngine::set_master_volume(float vol) {
    master_vol_.store(vol, std::memory_order_relaxed);
}

void SpatialAudioEngine::set_spatial_enabled(bool enabled) {
    spatial_enabled_.store(enabled, std::memory_order_relaxed);
}

void SpatialAudioEngine::enqueue_pcm24k_mono(const int16_t* samples, size_t count, uint32_t npc_handle, uint16_t emotion_id, bool cancel_prev) {
    if (cancel_prev) {
        cancel_all();
    }
    if (!samples || count == 0) return;

    Vec3 list, spk;
    float head = 0.0f;
    bool occl = false;
    HWAVEOUT hwo = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!wave_out_) {
            WAVEFORMATEX wfx{WAVE_FORMAT_PCM, 2, 24000, 24000 * 4, 4, 16, 0};
            if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, reinterpret_cast<DWORD_PTR>(wave_out_proc), 0, CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
                wave_out_ = hwo;
            }
        }
        drain_finished_locked();
        hwo = static_cast<HWAVEOUT>(wave_out_);
        list = listener_;
        head = heading_deg_;
        spk = speaker_;
        occl = occluded_;
    }
    if (!hwo) return;

    lipsync_.feed_pcm16(samples, count, npc_handle, emotion_id);

    auto gains = compute_spatial_gains(
        list, head, spk, occl,
        master_vol_.load(std::memory_order_relaxed),
        spatial_enabled_.load(std::memory_order_relaxed)
    );

    auto* blk = new WaveBlock();
    blk->stereo.resize(count * 2);
    blk->counter = &active_buffers_;
    blk->done_mu = &g_done_mu;
    blk->done_q = &g_done_q;

    float lp = lp_prev_;
    for (size_t i = 0; i < count; ++i) {
        float mono = static_cast<float>(samples[i]);
        if (gains.lowpass_alpha < 0.99f) {
            lp = lp + gains.lowpass_alpha * (mono - lp);
            mono = lp;
        }
        float l = std::clamp(mono * gains.left_gain, -32767.0f, 32767.0f);
        float r = std::clamp(mono * gains.right_gain, -32767.0f, 32767.0f);
        blk->stereo[i * 2] = static_cast<int16_t>(l);
        blk->stereo[i * 2 + 1] = static_cast<int16_t>(r);
    }
    lp_prev_ = lp;

    blk->hdr.lpData = reinterpret_cast<LPSTR>(blk->stereo.data());
    blk->hdr.dwBufferLength = static_cast<DWORD>(blk->stereo.size() * sizeof(int16_t));
    blk->hdr.dwUser = reinterpret_cast<DWORD_PTR>(blk);

    if (waveOutPrepareHeader(hwo, &blk->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        delete blk;
        return;
    }
    active_buffers_.fetch_add(1, std::memory_order_relaxed);
    if (waveOutWrite(hwo, &blk->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        active_buffers_.fetch_sub(1, std::memory_order_relaxed);
        waveOutUnprepareHeader(hwo, &blk->hdr, sizeof(WAVEHDR));
        delete blk;
    }
}

void SpatialAudioEngine::cancel_all() {
    std::lock_guard<std::mutex> lk(mu_);
    if (wave_out_) {
        waveOutReset(static_cast<HWAVEOUT>(wave_out_));
        drain_finished_locked();
    }
    lipsync_.reset();
    lp_prev_ = 0.0f;
}

bool SpatialAudioEngine::is_playing() const {
    return active_buffers_.load(std::memory_order_relaxed) > 0;
}

} // namespace leonida::audio
