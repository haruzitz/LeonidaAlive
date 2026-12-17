#include "../include/ipc_protocol.h"
#include "../include/json_min.h"
#include "../src/hud_overlay.h"
#include "../src/lipsync.h"
#include "../src/npc_actions.h"
#include "../src/spatial_audio.h"
#include "../src/vision_capture.h"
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

static void test_v130_gates_autoclose_targets_and_vision() {
    using namespace leonida::world;
    using namespace leonida::hud;

    // 1. Protagonist, scenario, weapon, and action lookups (MIT tables)
    assert(identify_protagonist_name(0xC2EF4E3028B7EF11ull) == "Jason");
    assert(identify_protagonist_name(0x0D55AC9A19F4487Aull) == "Lucia");
    assert(!lookup_scenario_ptbr(0x924F0761u).empty());
    assert(lookup_weapon_name(joaat32("WEAPON_UNARMED")) == "Desarmado");
    assert(!lookup_weapon_name(joaat32("WEAPON_PISTOL")).empty());
    assert(parse_action_kind("ligar_policia") == ActionKind::CallPolice);
    assert(parse_action_kind("dancar") == ActionKind::Dance);
    assert(parse_action_kind("tirar_foto") == ActionKind::TakePhoto);
    assert(parse_action_kind("maos_ao_alto") == ActionKind::HandsUp);

    // 2. Mouse2 lock-on priority & open_group listeners <= 8m
    std::vector<ScannedNPC> npcs(3);
    npcs[0].handle = EntityHandle16{10, 1}; npcs[0].distance = 2.0f; npcs[0].cone_dot = 0.8f;
    npcs[1].handle = EntityHandle16{20, 1}; npcs[1].distance = 5.5f; npcs[1].cone_dot = 0.7f; npcs[1].is_locked_on = true;
    npcs[2].handle = EntityHandle16{30, 1}; npcs[2].distance = 11.0f; npcs[2].cone_dot = 0.9f;
    int top_idx = select_and_rank_targets(npcs, 0);
    assert(top_idx == 0 && npcs[0].handle.short_id() == 20);
    auto group = collect_group_listener_indices(npcs, 8.0f, -0.25f, 4);
    assert(group.size() == 2); // excludes npc at 11.0m

    // 3. Single-bar HUD strict gating (pause/phone/focus/idle auto-hide)
    HudGate ok_gate{true, false, false};
    HudSnapshot s;
    s.phase = "speaking";
    s.subtitle = "Fala aí!";
    s.subtitle_until_ms = 5000;
    assert(should_display_hud(ok_gate, s, 2000));
    assert(!should_display_hud(HudGate{false, false, false}, s, 2000));
    assert(!should_display_hud(HudGate{true, true, false}, s, 2000));
    assert(!should_display_hud(HudGate{true, false, true}, s, 2000));

    HudSnapshot idle_clean;
    idle_clean.phase = "idle";
    assert(!should_display_hud(ok_gate, idle_clean, 2000));
    idle_clean.subtitle = "Ainda visível";
    idle_clean.subtitle_until_ms = 4000;
    assert(should_display_hud(ok_gate, idle_clean, 3000));
    assert(!should_display_hud(ok_gate, idle_clean, 4500));

    // 4. Auto-close session at > 10m or >= 12s inactivity
    assert(!should_autoclose_session("idle", true, 25.0f, 1000, 99000));
    assert(should_autoclose_session("thinking", true, 10.6f, 1000, 2000));
    assert(should_autoclose_session("thinking", true, 3.0f, 1000, 13000));
    assert(!should_autoclose_session("recording", true, 3.0f, 1000, 15000));

    // 5. Base64 vision frame helper
    const uint8_t sample_bytes[3] = {0xFF, 0xD8, 0xFF};
    assert(leonida::vision::base64_encode(sample_bytes, 3) == "/9j/");
}

int main() {
    test_ipc_framing();
    test_spatial_audio_math();
    test_lipsync_analyzer();
    test_world_weather_zone_and_signature();
    test_subtitle_wrapping_and_actions();
    test_v130_gates_autoclose_targets_and_vision();
    std::printf("[test_native_core] ALL C++20 v1.3.0 TESTS PASSED!\n");
    return 0;
}
