#include "../third_party/vise/vise.h"
#include "../include/ipc_protocol.h"
#include "../include/json_min.h"
#include "hud_overlay.h"
#include "ipc_client.h"
#include "lipsync.h"
#include "logger.h"
#include "npc_actions.h"
#include "spatial_audio.h"
#include "vision_capture.h"
#include "win32_gdi_overlay.h"
#include "world_scanner.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

const vise_host_api_v1* g_host = nullptr;
vise_handle_t g_script_handle{};
vise_handle_t g_hud_handle{};
vise_handle_t g_key_handle{};
vise_handle_t g_cmd_event_handle{};

std::atomic<bool> g_shutting_down{false};
std::atomic<bool> g_ptt_held{false};

// Conflict-free v1.3.0 Numpad defaults (100% live-editable via HUD / Dashboard / config)
std::atomic<uint32_t> g_vk_ptt{VK_NUMPAD2};      // 0x62 (Numpad 2)
std::atomic<uint32_t> g_vk_hud{VK_NUMPAD3};      // 0x63 (Numpad 3)
std::atomic<uint32_t> g_vk_text{VK_DIVIDE};      // 0x6F (Numpad /)
std::atomic<uint32_t> g_vk_cancel{VK_MULTIPLY};  // 0x6A (Numpad *)

std::atomic<bool> g_pending_ptt_start{false};
std::atomic<bool> g_pending_ptt_stop{false};
std::atomic<bool> g_pending_cancel{false};
std::atomic<bool> g_pending_hud_toggle{false};
std::atomic<bool> g_pending_text_toggle{false};
std::atomic<bool> g_overlay_key_cb_seen{false};

std::atomic<bool> g_vision_enabled{true};
std::atomic<bool> g_ambient_voice{true};
std::atomic<int>  g_city_density{45};
std::atomic<uint64_t> g_last_luau_ack_ms{0};
std::atomic<bool> g_luau_phone_open{false};

// GDI+ fallback UI state (activated automatically only when Luau ui_kit is inactive)
std::mutex g_fb_mu;
bool g_fb_menu_open = false;
bool g_fb_typing_open = false;
int  g_fb_cursor = 0;

leonida::audio::LipSyncAnalyzer g_lipsync;
leonida::audio::SpatialAudioEngine g_audio(g_lipsync);
leonida::hud::HudOverlay g_hud;
leonida::hud::Win32GdiOverlay g_gdi_overlay;
leonida::ipc::PipeClient g_pipe;
leonida::world::WorldScanner g_scanner;
leonida::world::NpcActionExecutor g_actions;
leonida::vision::VisionCapture g_vision;

std::mutex g_world_mu;
leonida::world::WorldSample g_latest_world;
std::atomic<uint32_t> g_active_speaker_short_id{0};
std::atomic<uint32_t> g_sticky_target_short_id{0};
uint32_t g_last_lock_short_id = 0;
bool g_engaged_active = false;

std::string get_self_dir() {
    HMODULE mod = nullptr;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&get_self_dir),
        &mod
    );
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".";
    std::string s(buf, n);
    size_t pos = s.find_last_of("\\/");
    return (pos == std::string::npos) ? "." : s.substr(0, pos);
}

void vise_log_info(const char* msg) {
    if (msg) leonida::log_line("INFO", "%s", msg);
    if (g_host && g_host->log && msg) {
        g_host->log(g_host->ctx, VISE_LOG_INFO, vise_str_view_t{msg, std::strlen(msg)});
    }
}

void emit_luau_event(const char* name, const std::string& json_payload) {
    if (!g_host || !g_host->emit_event) return;
    g_host->emit_event(
        g_host->ctx,
        vise_str_view_t{name, std::strlen(name)},
        vise_str_view_t{json_payload.data(), json_payload.size()},
        VISE_EVENT_EMIT_DEFERRED | VISE_EVENT_EMIT_EXCLUDE_SELF
    );
}

void sync_known_npc_names_from_json(const std::string& json) {
    size_t pos = 0;
    while ((pos = json.find("\"signature_hash\"", pos)) != std::string::npos) {
        size_t obj_end = json.find('}', pos);
        if (obj_end == std::string::npos) break;
        std::string sub = json.substr(pos, obj_end - pos + 1);
        std::string sig = leonida::json::extract_string(sub, "signature_hash", "");
        size_t obj_start = json.rfind('{', pos);
        if (obj_start != std::string::npos && obj_end > obj_start) {
            std::string full_obj = json.substr(obj_start, obj_end - obj_start + 1);
            std::string nm = leonida::json::extract_string(full_obj, "name", "");
            if (!sig.empty() && !nm.empty()) {
                g_scanner.register_known_name(sig, nm);
            }
        }
        pos = obj_end + 1;
    }
}

std::string build_npc_json_obj(const leonida::world::ScannedNPC& t) {
    char buf[768];
    std::snprintf(buf, sizeof(buf),
        R"({"handle":%u,"signature":"%s","name":"%s","gender":"%s","age_bracket":"%s","occupation":"%s","activity":"%s","distance":%.2f,"cone_dot":%.2f,"x":%.2f,"y":%.2f,"z":%.2f,"is_locked_on":%s})",
        t.handle.short_id(),
        t.signature.c_str(),
        leonida::json::escape(t.display_name).c_str(),
        t.gender.c_str(),
        t.age_bracket.c_str(),
        leonida::json::escape(t.role_ptbr).c_str(),
        leonida::json::escape(t.activity).c_str(),
        t.distance,
        t.cone_dot,
        t.pos.x, t.pos.y, t.pos.z,
        t.is_locked_on ? "true" : "false");
    return std::string(buf);
}

void trigger_vision_capture_if_enabled() {
    if (!g_vision_enabled.load(std::memory_order_relaxed)) return;
    HWND game = leonida::hud::find_game_window();
    if (!game) return;
    g_vision.capture_async(game, [](std::string b64, int w, int h) {
        if (b64.empty()) return;
        std::string frame = "{\"width\":" + std::to_string(w) + ",\"height\":" + std::to_string(h) +
                            ",\"image_b64\":\"" + b64 + "\"}";
        g_pipe.send_frame(leonida::ipc::OP_VISION_FRAME, 0, frame);
    });
}

void engage_mode_and_targets(const leonida::world::WorldSample& world, bool force_focus, std::string& out_mode, const leonida::world::ScannedNPC*& out_primary, std::string& out_listeners_json) {
    out_primary = nullptr;
    out_listeners_json = "[]";
    if (world.target_index < 0 || world.target_index >= static_cast<int>(world.nearby.size())) {
        out_mode = "focus_1on1";
        return;
    }
    const auto& primary = world.nearby[world.target_index];
    out_primary = &primary;

    const bool rmb_down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    const bool focus_1on1 = force_focus || primary.is_locked_on || primary.is_aimed ||
                            (rmb_down && primary.cone_dot >= 0.65f && primary.distance <= 10.0f);

    std::vector<uint32_t> participant_ids;
    std::vector<int> listener_idxs;
    if (focus_1on1) {
        out_mode = "focus_1on1";
        participant_ids.push_back(primary.handle.short_id());
        listener_idxs.push_back(world.target_index);
    } else {
        listener_idxs = leonida::world::collect_group_listener_indices(world.nearby, 8.0f, -0.25f, 4);
        if (std::find(listener_idxs.begin(), listener_idxs.end(), world.target_index) == listener_idxs.end()) {
            listener_idxs.insert(listener_idxs.begin(), world.target_index);
        }
        out_mode = (listener_idxs.size() >= 2) ? "open_group" : "focus_1on1";
        for (int idx : listener_idxs) {
            participant_ids.push_back(world.nearby[idx].handle.short_id());
        }
    }

    g_actions.engage_conversation(g_scanner, world, participant_ids);
    g_engaged_active = true;

    out_listeners_json = "[";
    for (size_t i = 0; i < listener_idxs.size(); ++i) {
        if (i > 0) out_listeners_json += ",";
        out_listeners_json += build_npc_json_obj(world.nearby[listener_idxs[i]]);
    }
    out_listeners_json += "]";
}

void dispatch_text_chat_with_world(const leonida::world::WorldSample& world, const std::string& text, const std::string& npc_id_override = "") {
    if (text.empty()) return;
    g_audio.cancel_all();
    trigger_vision_capture_if_enabled();

    std::string mode, listeners_json;
    const leonida::world::ScannedNPC* primary = nullptr;
    engage_mode_and_targets(world, !npc_id_override.empty(), mode, primary, listeners_json);

    std::string npc_id = npc_id_override;
    if (npc_id.empty() && primary) {
        npc_id = primary->signature;
        g_sticky_target_short_id.store(primary->handle.short_id(), std::memory_order_relaxed);
    }
    leonida::log_line("INFO", "TextChat mode=%s target=%s len=%zu", mode.c_str(), primary ? primary->display_name.c_str() : npc_id.c_str(), text.size());

    std::string msg = "{\"text\":\"" + leonida::json::escape(text) +
                      "\",\"npc_id\":\"" + leonida::json::escape(npc_id) +
                      "\",\"mode\":\"" + mode +
                      "\",\"listeners\":" + listeners_json + "}";
    g_pipe.send_frame(leonida::ipc::OP_TEXT_CHAT, 0, msg);
}

void handle_daemon_frame(const leonida::ipc::Frame& f) {
    using namespace leonida::ipc;
    if (f.opcode == OP_AUDIO_PCM_CHUNK) {
        AudioChunkHeader hdr{};
        if (decode_audio_header(f.payload.data(), f.payload.size(), hdr)) {
            const size_t pcm_bytes = f.payload.size() - kAudioHeaderSize;
            const int16_t* samples = reinterpret_cast<const int16_t*>(f.payload.data() + kAudioHeaderSize);
            const size_t count = pcm_bytes / sizeof(int16_t);
            const bool cancel_prev = (hdr.flags & AUDIO_FLAG_CANCEL_PREVIOUS) != 0;
            if (hdr.npc_handle != 0) {
                g_active_speaker_short_id.store(hdr.npc_handle, std::memory_order_relaxed);
            }
            g_audio.enqueue_pcm24k_mono(samples, count, hdr.npc_handle, hdr.emotion_id, cancel_prev);
        }
        return;
    }

    std::string json(reinterpret_cast<const char*>(f.payload.data()), f.payload.size());
    switch (f.opcode) {
    case OP_HELLO_DAEMON:
    case OP_CONFIG_PATCH: {
        double vol = leonida::json::extract_number(json, "master_volume", 1.0);
        g_audio.set_master_volume(static_cast<float>(vol));
        uint32_t ptt = static_cast<uint32_t>(leonida::json::extract_number(json, "ptt_key", 0));
        uint32_t hud = static_cast<uint32_t>(leonida::json::extract_number(json, "hud_toggle_key", 0));
        uint32_t txt = static_cast<uint32_t>(leonida::json::extract_number(json, "text_chat_key", 0));
        uint32_t can = static_cast<uint32_t>(leonida::json::extract_number(json, "cancel_key", 0));
        if (ptt > 0) g_vk_ptt.store(ptt);
        if (hud > 0) g_vk_hud.store(hud);
        if (txt > 0) g_vk_text.store(txt);
        if (can > 0) g_vk_cancel.store(can);
        if (json.find("\"vision_enabled\"") != std::string::npos) {
            g_vision_enabled.store(leonida::json::extract_bool(json, "vision_enabled", true));
        }
        if (json.find("\"ambient_voice_enabled\"") != std::string::npos) {
            g_ambient_voice.store(leonida::json::extract_bool(json, "ambient_voice_enabled", true));
        }
        double dens = leonida::json::extract_number(json, "city_life_density", -1.0);
        if (dens >= 0.0) g_city_density.store(static_cast<int>(dens));
        emit_luau_event("leonida_alive:config", json);
        break;
    }
    case OP_HUD_STATE_PUSH: {
        g_hud.update_from_json(json, true);
        std::string ph = leonida::json::extract_string(json, "phase", "");
        if (ph == "speaking" || ph == "error" || ph == "thinking") {
            int lat = static_cast<int>(leonida::json::extract_number(json, "latency_ms", 0.0));
            std::string prov = leonida::json::extract_string(json, "provider", "");
            std::string err = leonida::json::extract_string(json, "error_text", "");
            if (ph == "speaking" || ph == "error") {
                leonida::log_line(ph == "error" ? "WARN" : "INFO", "HUD phase=%s prov=%s latency=%dms err=%s",
                    ph.c_str(), prov.c_str(), lat, err.c_str());
            }
        }
        emit_luau_event("leonida_alive:hud_state", json);
        break;
    }
    case OP_NPC_ACTION_CMD: {
        uint32_t h = static_cast<uint32_t>(leonida::json::extract_number(json, "npc_handle", 0));
        uint32_t target_h = static_cast<uint32_t>(leonida::json::extract_number(json, "target_handle", 0));
        std::string sig = leonida::json::extract_string(json, "npc_id", "");
        std::string act = leonida::json::extract_string(json, "action", "nenhuma");
        std::string mood = leonida::json::extract_string(json, "mood", "neutro");
        leonida::log_line("INFO", "NPC action=%s mood=%s handle=%u", act.c_str(), mood.c_str(), h);
        g_actions.enqueue(h, sig, act, mood, target_h);
        break;
    }
    case OP_PHONE_SYNC:
        emit_luau_event("leonida_alive:phone_sync", json);
        break;
    case OP_KEY_HEALTH_PUSH:
        emit_luau_event("leonida_alive:key_health", json);
        break;
    case OP_WORLD_SIM_PUSH:
        sync_known_npc_names_from_json(json);
        emit_luau_event("leonida_alive:world_sim", json);
        break;
    default:
        break;
    }
}

void VISE_CALL on_hud_draw(void*, const vise_draw_api_v1* draw) {
    g_hud.set_daemon_status(g_pipe.is_connected());
    g_hud.render(draw);
}

void VISE_CALL on_key_event(void*, uint32_t vk_code, int32_t down, uint32_t modifiers) {
    g_overlay_key_cb_seen.store(true, std::memory_order_relaxed);
    if ((modifiers & VISE_KEY_MOD_REPEAT) != 0) return;

    if (vk_code == g_vk_ptt.load(std::memory_order_relaxed)) {
        if (down && !g_ptt_held.exchange(true)) {
            g_pending_ptt_start.store(true, std::memory_order_release);
        } else if (!down && g_ptt_held.exchange(false)) {
            g_pending_ptt_stop.store(true, std::memory_order_release);
        }
        return;
    }
    if (!down) return;
    if (vk_code == g_vk_cancel.load(std::memory_order_relaxed)) {
        g_pending_cancel.store(true, std::memory_order_release);
    } else if (vk_code == g_vk_hud.load(std::memory_order_relaxed)) {
        g_pending_hud_toggle.store(true, std::memory_order_release);
    } else if (vk_code == g_vk_text.load(std::memory_order_relaxed)) {
        g_pending_text_toggle.store(true, std::memory_order_release);
    }
}

void VISE_CALL on_luau_command(void*, vise_str_view_t, vise_str_view_t payload_json) {
    if (!payload_json.data || payload_json.len == 0) return;
    std::string payload(payload_json.data, payload_json.len);
    std::string cmd = leonida::json::extract_string(payload, "cmd", "");
    if (cmd == "luau_ack") {
        g_last_luau_ack_ms.store(GetTickCount64(), std::memory_order_relaxed);
        std::lock_guard<std::mutex> lk(g_fb_mu);
        if (g_fb_menu_open || g_fb_typing_open) {
            g_fb_menu_open = false;
            g_fb_typing_open = false;
            g_hud.set_fallback_state(false, false, 0, g_ambient_voice.load(), g_vision_enabled.load(), g_city_density.load());
        }
        return;
    }
    if (cmd == "phone_state") {
        g_luau_phone_open.store(leonida::json::extract_bool(payload, "open", false), std::memory_order_relaxed);
        return;
    }
    if (cmd == "cancel") {
        g_audio.cancel_all();
        g_pipe.send_frame(leonida::ipc::OP_CANCEL_SPEECH, 0, "{}");
    } else if (cmd == "open_text_chat") {
        g_pending_text_toggle.store(true, std::memory_order_release);
    } else if (cmd == "text_chat") {
        std::string text = leonida::json::extract_string(payload, "text", "");
        std::string npc_id = leonida::json::extract_string(payload, "npc_id", "");
        leonida::world::WorldSample world;
        {
            std::lock_guard<std::mutex> lk(g_world_mu);
            world = g_latest_world;
        }
        dispatch_text_chat_with_world(world, text, npc_id);
    } else {
        if (cmd == "toggle_vision") {
            g_vision_enabled.store(leonida::json::extract_bool(payload, "enabled", true));
        } else if (cmd == "toggle_ambient_voice") {
            g_ambient_voice.store(leonida::json::extract_bool(payload, "enabled", true));
        } else if (cmd == "set_density") {
            g_city_density.store(static_cast<int>(leonida::json::extract_number(payload, "density", 45.0)));
        }
        g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, payload);
    }
}

void VISE_CALL script_fiber_main(void*) {
    g_scanner.init(g_host);
    g_actions.init(g_host);

    auto last_snapshot = std::chrono::steady_clock::now();
    auto last_shoot_event = std::chrono::steady_clock::now() - std::chrono::seconds(90);

    bool prev_ptt = false;
    bool prev_hud = false;
    bool prev_text = false;
    bool prev_cancel = false;
    bool prev_up = false, prev_down = false, prev_left = false, prev_right = false, prev_enter = false, prev_esc = false;

    static constexpr const char* kFallbackPhrases[6] = {
        "E aí, tudo tranquilo por aqui?",
        "Que lugar maneiro! Qual é a boa hoje?",
        "Ei, tá a fim de dar um rolê comigo?",
        "Entra no carro, bora sair daqui!",
        "Fica na boa, não quero confusão.",
        "Já ouviu alguma fofoca quente hoje?"
    };

    while (!g_shutting_down.load(std::memory_order_relaxed)) {
        g_hud.set_daemon_status(g_pipe.is_connected());
        const bool focused = leonida::hud::is_game_window_focused();

        // Direct 60Hz key polling when DX12 ImGui overlay is disabled (enable_overlay=false),
        // strictly gated by GTA VI window foreground focus!
        if (!g_overlay_key_cb_seen.load(std::memory_order_relaxed)) {
            if (!focused) {
                if (prev_ptt && g_ptt_held.exchange(false)) {
                    g_pending_ptt_stop.store(true, std::memory_order_release);
                }
                prev_ptt = prev_hud = prev_text = prev_cancel = false;
                prev_up = prev_down = prev_left = prev_right = prev_enter = prev_esc = false;
            } else {
                bool ptt_down = (GetAsyncKeyState(static_cast<int>(g_vk_ptt.load(std::memory_order_relaxed))) & 0x8000) != 0;
                bool hud_down = (GetAsyncKeyState(static_cast<int>(g_vk_hud.load(std::memory_order_relaxed))) & 0x8000) != 0;
                bool text_down = (GetAsyncKeyState(static_cast<int>(g_vk_text.load(std::memory_order_relaxed))) & 0x8000) != 0;
                bool cancel_down = (GetAsyncKeyState(static_cast<int>(g_vk_cancel.load(std::memory_order_relaxed))) & 0x8000) != 0;

                if (ptt_down && !prev_ptt) {
                    if (!g_ptt_held.exchange(true)) {
                        leonida::log_line("INFO", "Hotkey detected: PTT down");
                        g_pending_ptt_start.store(true, std::memory_order_release);
                    }
                } else if (!ptt_down && prev_ptt) {
                    if (g_ptt_held.exchange(false)) {
                        leonida::log_line("INFO", "Hotkey detected: PTT up");
                        g_pending_ptt_stop.store(true, std::memory_order_release);
                    }
                }
                if (hud_down && !prev_hud) {
                    leonida::log_line("INFO", "Hotkey detected: HUD toggle (Numpad 3)");
                    g_pending_hud_toggle.store(true, std::memory_order_release);
                }
                if (text_down && !prev_text) {
                    leonida::log_line("INFO", "Hotkey detected: Text chat (Numpad /)");
                    g_pending_text_toggle.store(true, std::memory_order_release);
                }
                if (cancel_down && !prev_cancel) {
                    leonida::log_line("INFO", "Hotkey detected: Cancel speech (Numpad *)");
                    g_pending_cancel.store(true, std::memory_order_release);
                }

                // Fallback menu/typing navigation keys (ONLY active when fallback panel is open)
                bool fb_active = false;
                {
                    std::lock_guard<std::mutex> lk(g_fb_mu);
                    fb_active = g_fb_menu_open || g_fb_typing_open;
                }
                if (fb_active) {
                    bool up_d = (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
                    bool dn_d = (GetAsyncKeyState(VK_DOWN) & 0x8000) != 0;
                    bool lt_d = (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0;
                    bool rt_d = (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
                    bool en_d = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;
                    bool es_d = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;

                    std::string fb_send_phrase;
                    bool changed = false;
                    {
                        std::lock_guard<std::mutex> lk(g_fb_mu);
                        const int max_items = g_fb_typing_open ? 6 : 5;
                        if (up_d && !prev_up) { g_fb_cursor = (g_fb_cursor + max_items - 1) % max_items; changed = true; }
                        if (dn_d && !prev_down) { g_fb_cursor = (g_fb_cursor + 1) % max_items; changed = true; }
                        if (es_d && !prev_esc) { g_fb_menu_open = false; g_fb_typing_open = false; changed = true; }
                        if (g_fb_menu_open && (lt_d && !prev_left || rt_d && !prev_right || en_d && !prev_enter)) {
                            int dir = (lt_d && !prev_left) ? -1 : 1;
                            if (g_fb_cursor == 0) {
                                bool nv = !g_ambient_voice.load();
                                g_ambient_voice.store(nv);
                                g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, nv ? R"({"cmd":"toggle_ambient_voice","enabled":true})" : R"({"cmd":"toggle_ambient_voice","enabled":false})");
                                changed = true;
                            } else if (g_fb_cursor == 1) {
                                bool nv = !g_vision_enabled.load();
                                g_vision_enabled.store(nv);
                                g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, nv ? R"({"cmd":"toggle_vision","enabled":true})" : R"({"cmd":"toggle_vision","enabled":false})");
                                changed = true;
                            } else if (g_fb_cursor == 2) {
                                int nd = std::max(0, std::min(100, g_city_density.load() + dir * 10));
                                g_city_density.store(nd);
                                g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, "{\"cmd\":\"set_density\",\"density\":" + std::to_string(nd) + "}");
                                changed = true;
                            } else if (g_fb_cursor == 3 && en_d && !prev_enter) {
                                g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, R"({"cmd":"test_mic"})");
                            } else if (g_fb_cursor == 4 && en_d && !prev_enter) {
                                g_fb_menu_open = false;
                                changed = true;
                            }
                        } else if (g_fb_typing_open && en_d && !prev_enter) {
                            fb_send_phrase = kFallbackPhrases[std::max(0, std::min(5, g_fb_cursor))];
                            g_fb_typing_open = false;
                            changed = true;
                        }
                        if (changed) {
                            g_hud.set_fallback_state(g_fb_menu_open, g_fb_typing_open, g_fb_cursor, g_ambient_voice.load(), g_vision_enabled.load(), g_city_density.load());
                        }
                    }
                    if (!fb_send_phrase.empty()) {
                        leonida::world::WorldSample cur_w;
                        {
                            std::lock_guard<std::mutex> lk(g_world_mu);
                            cur_w = g_latest_world;
                        }
                        dispatch_text_chat_with_world(cur_w, fb_send_phrase);
                    }
                    prev_up = up_d; prev_down = dn_d; prev_left = lt_d; prev_right = rt_d; prev_enter = en_d; prev_esc = es_d;
                } else {
                    prev_up = prev_down = prev_left = prev_right = prev_enter = prev_esc = false;
                }

                prev_ptt = ptt_down;
                prev_hud = hud_down;
                prev_text = text_down;
                prev_cancel = cancel_down;
            }
        }

        const uint64_t now_tick_ms = GetTickCount64();
        const uint64_t ack_age_ms = now_tick_ms - g_last_luau_ack_ms.load(std::memory_order_relaxed);
        const bool luau_alive = (g_last_luau_ack_ms.load(std::memory_order_relaxed) > 0 && ack_age_ms <= 5000);

        if (g_pending_hud_toggle.exchange(false)) {
            if (luau_alive) {
                emit_luau_event("leonida_alive:toggle_hud", "{}");
            } else {
                std::lock_guard<std::mutex> lk(g_fb_mu);
                g_fb_typing_open = false;
                g_fb_menu_open = !g_fb_menu_open;
                g_fb_cursor = 0;
                g_hud.set_fallback_state(g_fb_menu_open, false, 0, g_ambient_voice.load(), g_vision_enabled.load(), g_city_density.load());
                leonida::log_line("INFO", "Luau ui_kit inactive (ack_age=%llums); toggled GDI+ fallback menu=%d", static_cast<unsigned long long>(ack_age_ms), g_fb_menu_open ? 1 : 0);
            }
        }

        auto now = std::chrono::steady_clock::now();
        bool need_snap = (now - last_snapshot >= std::chrono::milliseconds(200)) ||
                         g_pending_ptt_start.load(std::memory_order_relaxed) ||
                         g_pending_text_toggle.load(std::memory_order_relaxed);

        leonida::world::WorldSample world;
        if (need_snap) {
            world = g_scanner.sample(g_sticky_target_short_id.load(std::memory_order_relaxed));
            {
                std::lock_guard<std::mutex> lk(g_world_mu);
                g_latest_world = world;
            }

            // Update strict UI/pause/phone/focus gate
            leonida::hud::HudGate gate{};
            gate.game_focused = focused;
            gate.ui_blocked = world.ui_blocked;
            gate.phone_open = world.phone_open || g_luau_phone_open.load(std::memory_order_relaxed);
            g_hud.set_gate(gate);

            // Update Win32 GDI+ HUD target preview
            leonida::hud::FocusedTargetInfo foc{};
            uint32_t locked_sid = 0;
            std::string locked_json = R"({"active":false})";
            if (world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
                const auto& t = world.nearby[world.target_index];
                foc.valid = true;
                foc.short_id = t.handle.short_id();
                foc.name = t.display_name;
                foc.gender = t.gender;
                foc.role_ptbr = t.role_ptbr;
                foc.distance = t.distance;
                const bool rmb_down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
                if (t.is_locked_on || (rmb_down && t.cone_dot >= 0.65f && t.distance <= 8.0f)) {
                    locked_sid = foc.short_id;
                    locked_json = R"({"active":true,"target_name":")" + leonida::json::escape(t.display_name) +
                                  R"(","target_id":")" + leonida::json::escape(t.signature) +
                                  R"(","handle":)" + std::to_string(locked_sid) +
                                  R"(,"distance":)" + std::to_string(t.distance) + "}";
                }
            }
            g_hud.set_focused_target(foc);

            if (locked_sid != g_last_lock_short_id) {
                g_last_lock_short_id = locked_sid;
                emit_luau_event("leonida_alive:lock_target", locked_json);
                if (locked_sid != 0) {
                    g_actions.engage_conversation(g_scanner, world, {locked_sid});
                    g_engaged_active = true;
                }
            }

            if (now - last_snapshot >= std::chrono::milliseconds(200)) {
                last_snapshot = now;
                g_pipe.send_frame(leonida::ipc::OP_WORLD_SNAPSHOT, 0, g_scanner.build_snapshot_json(world));
            }
            if (world.player_shooting && (now - last_shoot_event >= std::chrono::seconds(90))) {
                last_shoot_event = now;
                std::string ev = R"({"event_type":"shootout","zone":")" + leonida::json::escape(world.zone) +
                                 R"(","summary":"Disparos ouvidos perto de )" + leonida::json::escape(world.zone) +
                                 R"(","severity":4})";
                g_pipe.send_frame(leonida::ipc::OP_WORLD_EVENT, 0, ev);
            }
        } else {
            std::lock_guard<std::mutex> lk(g_world_mu);
            world = g_latest_world;
        }

        // Auto-cancel & release conversation on user cancel, distance > 10m, or 12s inactivity
        leonida::hud::HudSnapshot hud_now = g_hud.snapshot();
        bool do_cancel = g_pending_cancel.exchange(false);
        float sticky_dist = 0.0f;
        bool sticky_found = false;
        uint32_t sticky_id = g_sticky_target_short_id.load(std::memory_order_relaxed);
        if (sticky_id != 0) {
            for (const auto& n : world.nearby) {
                if (n.handle.short_id() == sticky_id) {
                    sticky_found = true;
                    sticky_dist = n.distance;
                    break;
                }
            }
        }
        if (!do_cancel && leonida::hud::should_autoclose_session(hud_now.phase, sticky_found, sticky_dist, hud_now.last_activity_ms, now_tick_ms)) {
            leonida::log_line("INFO", "Auto-closing HUD session (phase=%s dist=%.1fm)", hud_now.phase.c_str(), sticky_dist);
            do_cancel = true;
        }
        if (do_cancel) {
            g_audio.cancel_all();
            g_pipe.send_frame(leonida::ipc::OP_CANCEL_SPEECH, 0, "{}");
            g_actions.release_conversation(g_scanner, world);
            g_engaged_active = false;
            g_sticky_target_short_id.store(0, std::memory_order_relaxed);
            g_hud.reset_to_idle();
        } else if (g_engaged_active && hud_now.phase == "idle" && !g_audio.is_playing() && g_last_lock_short_id == 0 && !g_ptt_held.load()) {
            g_actions.release_conversation(g_scanner, world);
            g_engaged_active = false;
            g_sticky_target_short_id.store(0, std::memory_order_relaxed);
        }

        // Toggle quick text-chat via ui_kit.luau or GDI+ fallback (Numpad /)
        if (g_pending_text_toggle.exchange(false)) {
            if (luau_alive) {
                std::string tname = "Cidadão Próximo";
                std::string tgen = "male";
                std::string trole = "Morador";
                std::string tsig;
                if (world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
                    const auto& t = world.nearby[world.target_index];
                    tname = t.display_name;
                    tgen  = t.gender;
                    trole = t.role_ptbr;
                    tsig  = t.signature;
                    g_sticky_target_short_id.store(t.handle.short_id(), std::memory_order_relaxed);
                    g_actions.engage_conversation(g_scanner, world, {t.handle.short_id()});
                    g_engaged_active = true;
                }
                std::string ev = "{\"target_name\":\"" + leonida::json::escape(tname) +
                                 "\",\"target_gender\":\"" + leonida::json::escape(tgen) +
                                 "\",\"target_role\":\"" + leonida::json::escape(trole) +
                                 "\",\"target_id\":\"" + leonida::json::escape(tsig) + "\"}";
                emit_luau_event("leonida_alive:toggle_text_chat", ev);
            } else {
                std::lock_guard<std::mutex> lk(g_fb_mu);
                g_fb_menu_open = false;
                g_fb_typing_open = !g_fb_typing_open;
                g_fb_cursor = 0;
                g_hud.set_fallback_state(false, g_fb_typing_open, 0, g_ambient_voice.load(), g_vision_enabled.load(), g_city_density.load());
            }
        }

        // PTT start (P0 priority: stops & turns NPC(s), captures optional vision frame, preempts ambient chatter!)
        if (g_pending_ptt_start.exchange(false)) {
            g_audio.cancel_all();
            trigger_vision_capture_if_enabled();

            std::string mode, listeners_json;
            const leonida::world::ScannedNPC* primary = nullptr;
            engage_mode_and_targets(world, false, mode, primary, listeners_json);

            std::string tname = "Cidadão Próximo";
            std::string tgen = "male";
            std::string trole = "Morador";
            std::string payload = "{\"mode\":\"" + mode + "\",\"listeners\":" + listeners_json + "}";
            if (primary) {
                tname = primary->display_name;
                tgen  = primary->gender;
                trole = primary->role_ptbr;
                g_sticky_target_short_id.store(primary->handle.short_id(), std::memory_order_relaxed);
                payload = "{\"mode\":\"" + mode + "\",\"target\":" + build_npc_json_obj(*primary) + ",\"listeners\":" + listeners_json + "}";
                leonida::log_line("INFO", "PTT start mode=%s target=%s (%s, %.1fm, locked=%d)",
                    mode.c_str(), tname.c_str(), tgen.c_str(), primary->distance, primary->is_locked_on ? 1 : 0);
            } else {
                leonida::log_line("INFO", "PTT start with no nearby target");
            }
            g_hud.set_local_recording(tname, tgen, trole);
            emit_luau_event("leonida_alive:hud_state",
                std::string(R"({"phase":"recording","target_name":")") + leonida::json::escape(tname) +
                R"(","target_gender":")" + leonida::json::escape(tgen) + R"(","subtitle":""})");
            g_pipe.send_frame(leonida::ipc::OP_PTT_START, 0, payload);
        }
        if (g_pending_ptt_stop.exchange(false)) {
            g_pipe.send_frame(leonida::ipc::OP_PTT_STOP, 0, "{}");
        }

        // 60Hz hardware-cursor lip-sync & 3D speaker position tracking
        g_audio.tick_playback_lipsync(0.016f);
        if (g_audio.is_playing()) {
            uint32_t spk_id = g_audio.active_speaker();
            if (spk_id == 0) spk_id = g_active_speaker_short_id.load(std::memory_order_relaxed);
            auto ped = g_scanner.find_by_short_id(spk_id);
            leonida::audio::Vec3 spk_pos = world.player_pos;
            if (ped.valid()) {
                g_scanner.get_ped_head_coords(ped, spk_pos);
            }
            float cam_heading_deg = std::atan2(-world.cam_fwd_x, world.cam_fwd_y) * 57.2957795f;
            g_audio.set_spatial_state(world.cam_pos, cam_heading_deg, spk_pos, false);
        }

        g_actions.tick(g_scanner, world, g_lipsync.snapshot());

        if (g_host && g_host->script_wait) {
            g_host->script_wait(g_host->ctx, 16.0);
        } else {
            Sleep(16);
        }
    }
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!vise_host_compatible(host) || !info) {
        return VISE_ERR_ABI_MISMATCH;
    }
    g_host = host;
    leonida::init_logger(get_self_dir() + "\\LeonidaAlive.log");

    info->size = sizeof(vise_plugin_info_v1);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = VISE_ABI_MINOR;
    info->name    = vise_str_view_t{"Leonida Alive", 13};
    info->version = vise_str_view_t{"1.3.0", 5};
    info->author  = vise_str_view_t{"haruzitz", 8};

    g_audio.init();
    g_gdi_overlay.start(&g_hud);
    g_pipe.start(get_self_dir(), handle_daemon_frame);

    if (host->register_script) {
        host->register_script(host->ctx, script_fiber_main, nullptr, &g_script_handle);
    }
    if (host->register_hud) {
        host->register_hud(host->ctx, on_hud_draw, nullptr, &g_hud_handle);
    }
    if (host->register_key) {
        host->register_key(host->ctx, on_key_event, nullptr, &g_key_handle);
    }
    if (host->subscribe_event) {
        const char* cmd_ev = "leonida_alive:cmd";
        host->subscribe_event(host->ctx, vise_str_view_t{cmd_ev, std::strlen(cmd_ev)}, on_luau_command, nullptr, &g_cmd_event_handle);
    }

    vise_log_info("[LeonidaAlive v1.3.0] Carregado (Barra unica + Visao + Mouse2 + Grupo + Anti-Zumbi).");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    g_shutting_down.store(true, std::memory_order_relaxed);
    if (host) {
        if (vise_handle_valid(g_cmd_event_handle) && host->unsubscribe_event) host->unsubscribe_event(host->ctx, g_cmd_event_handle);
        if (vise_handle_valid(g_key_handle) && host->unregister_key) host->unregister_key(host->ctx, g_key_handle);
        if (vise_handle_valid(g_hud_handle) && host->unregister_hud) host->unregister_hud(host->ctx, g_hud_handle);
        if (vise_handle_valid(g_script_handle) && host->unregister_script) host->unregister_script(host->ctx, g_script_handle);
    }
    g_pipe.stop();
    g_gdi_overlay.stop();
    g_audio.shutdown();
    leonida::shutdown_logger();
}
