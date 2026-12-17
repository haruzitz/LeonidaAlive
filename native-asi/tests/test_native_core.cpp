#include "../include/ipc_protocol.h"
#include "../include/json_min.h"
#include "../src/lipsync.h"
#include "../src/spatial_audio.h"
#include "../src/npc_actions.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

static void test_ipc_framing() {
    std::string payload = R"({"phase":"speaking","latency_ms":1420})";
    auto frame = leonida::ipc::encode_json_frame(leonida::ipc::OP_HUD_STATE_PUSH, 99, payload);
    assert(frame.size() == leonida::ipc::kFrameHeaderSize + payload.size());
    assert(leonida::ipc::read_u32_le(frame.data()) == payload.size());
    assert(frame[4] == leonida::ipc::OP_HUD_STATE_PUSH);
    assert(leonida::ipc::read_u32_le(frame.data() + 5) == 99);

    leonida::ipc::AudioChunkHeader ah{};
    uint8_t raw[20]{};
    leonida::ipc::write_u32_le(raw + 0, 12);
    leonida::ipc::write_u32_le(raw + 4, 345);
    leonida::ipc::write_u32_le(raw + 8, 2);
    leonida::ipc::write_u32_le(raw + 12, 24000);
    leonida::ipc::write_u16_le(raw + 16, leonida::ipc::AUDIO_FLAG_CANCEL_PREVIOUS);
    leonida::ipc::write_u16_le(raw + 18, 1);
    assert(leonida::ipc::decode_audio_header(raw, sizeof(raw), ah));
    assert(ah.speech_id == 12 && ah.npc_handle == 345 && ah.sample_rate == 24000 && ah.emotion_id == 1);
}

static void test_spatial_audio_math() {
    using namespace leonida::audio;
    Vec3 listener{0, 0, 0};
    // Speaker directly to the right (+X when heading=0 faces +Y)
    auto right = compute_spatial_gains(listener, 0.0f, Vec3{5.0f, 0.0f, 0.0f}, false, 1.0f, true);
    assert(right.right_gain > right.left_gain);
    assert(right.lowpass_alpha == 1.0f);

    // Occluded behind wall reduces gain and sets lowpass filter
    auto occ = compute_spatial_gains(listener, 0.0f, Vec3{5.0f, 0.0f, 0.0f}, true, 1.0f, true);
    assert(occ.lowpass_alpha < 0.5f);
    assert(occ.right_gain < right.right_gain);
}

static void test_lipsync_analyzer() {
    leonida::audio::LipSyncAnalyzer lip;
    std::vector<int16_t> sine(480);
    for (size_t i = 0; i < sine.size(); ++i) {
        sine[i] = static_cast<int16_t>(16000.0 * std::sin(static_cast<double>(i) * 0.2));
    }
    lip.feed_pcm16(sine.data(), sine.size(), 777, 1);
    auto st = lip.snapshot();
    assert(st.mouth_open > 0.3f);
    assert(st.active_npc_handle == 777);
    assert(st.viseme != leonida::audio::Viseme::SIL);

    for (int i = 0; i < 12; ++i) lip.decay_tick(0.03f);
    assert(lip.snapshot().mouth_open < 0.05f);
}

static void test_action_parser_and_json() {
    assert(leonida::world::parse_action_kind("seguir") == leonida::world::ActionKind::Follow);
    assert(leonida::world::parse_action_kind("attack") == leonida::world::ActionKind::Attack);
    assert(leonida::world::parse_action_kind("dispensar") == leonida::world::ActionKind::Cancel);
    std::string js = R"({"phase":"thinking","latency_ms":812,"target_name":"Mateus"})";
    assert(leonida::json::extract_string(js, "phase") == "thinking");
    assert(leonida::json::extract_number(js, "latency_ms") == 812.0);
}

int main() {
    test_ipc_framing();
    test_spatial_audio_math();
    test_lipsync_analyzer();
    test_action_parser_and_json();
    std::printf("[test_native_core] ALL C++20 TESTS PASSED!\n");
    return 0;
}
