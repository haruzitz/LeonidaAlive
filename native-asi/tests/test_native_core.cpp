#include "../include/ipc_protocol.h"
#include "../include/json_min.h"
#include "../src/hud_overlay.h"
#include "../src/lipsync.h"
#include "../src/npc_actions.h"
#include "../src/spatial_audio.h"
#include "../src/world_scanner.h"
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
    auto right = compute_spatial_gains(listener, 0.0f, Vec3{5.0f, 0.0f, 0.0f}, false, 1.0f, true);
    assert(right.right_gain > right.left_gain);
    assert(right.lowpass_alpha == 1.0f);

    auto occ = compute_spatial_gains(listener, 0.0f, Vec3{5.0f, 0.0f, 0.0f}, true, 1.0f, true);
    assert(occ.lowpass_alpha < 0.5f);
    assert(occ.right_gain < right.right_gain);
}

static void test_lipsync_analyzer() {
    leonida::audio::LipSyncAnalyzer lip;
    std::vector<int16_t> sine(960);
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

static void test_world_weather_zone_and_signature() {
    using namespace leonida::world;
    assert(weather_from_joaat32(joaat32("thunderstorm")) == "Tempestade");
    assert(weather_from_joaat32(joaat32("extrasunny")) == "Sol Forte");
    assert(resolve_leonida_zone(205.0f, -1515.0f) == "Ocean Beach");
    assert(resolve_leonida_zone(-6370.0f, 3840.0f) == "Port Gellhorn");
    assert(resolve_leonida_zone(-2275.0f, -5708.0f) == "Vice Keys");

    EntityHandle16 h{0x12340055ull, 0x99ull};
    std::string sig = build_stable_npc_signature(0x4BEC7AD8E68C98D3ull, "female", h);
    assert(sig.find("ped_f_") == 0);
    std::string name = deterministic_npc_name(sig, "female");
    assert(!name.empty() && name.find(' ') != std::string::npos);
}

static void test_subtitle_wrapping_and_actions() {
    using namespace leonida::world;
    assert(parse_action_kind("seguir") == ActionKind::Follow);
    assert(parse_action_kind("entrar_carro") == ActionKind::EnterVehicle);
    assert(parse_action_kind("fugir") == ActionKind::Flee);
    assert(parse_action_kind("acenar") == ActionKind::Wave);
    assert(parse_action_kind("face_entity") == ActionKind::FaceEntity);
    assert(parse_action_kind("dispensar") == ActionKind::Cancel);

    std::string long_sub = "\"Olha só, aqui em Ocean Beach o trânsito tá completamente maluco hoje por causa daquela perseguição perto da avenida principal, melhor tomar cuidado com as viaturas dobrando a esquina!\"";
    auto wrapped = leonida::hud::wrap_subtitle_lines(long_sub, 68, 3);
    assert(wrapped.size() == 3);
    assert(!wrapped[0].empty() && !wrapped[1].empty() && !wrapped[2].empty());
}

int main() {
    test_ipc_framing();
    test_spatial_audio_math();
    test_lipsync_analyzer();
    test_world_weather_zone_and_signature();
    test_subtitle_wrapping_and_actions();
    std::printf("[test_native_core] ALL C++20 v1.1.0 TESTS PASSED!\n");
    return 0;
}
