#include "../third_party/vise/vise.h"
#include "../include/ipc_protocol.h"
#include "../include/json_min.h"
#include "hud_overlay.h"
#include "ipc_client.h"
#include "lipsync.h"
#include "npc_actions.h"
#include "spatial_audio.h"
#include "world_scanner.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace {

const vise_host_api_v1* g_host = nullptr;
vise_handle_t g_script_handle{};
vise_handle_t g_hud_handle{};
vise_handle_t g_key_handle{};
vise_handle_t g_cmd_event_handle{};

std::atomic<bool> g_shutting_down{false};
std::atomic<bool> g_ptt_held{false};

// Conflict-free v1.1.0 Numpad defaults (100% live-editable via Dashboard / config)
std::atomic<uint32_t> g_vk_ptt{VK_NUMPAD2};      // 0x62 (Numpad 2)
std::atomic<uint32_t> g_vk_hud{VK_NUMPAD3};      // 0x63 (Numpad 3)
std::atomic<uint32_t> g_vk_text{VK_DIVIDE};      // 0x6F (Numpad /)
std::atomic<uint32_t> g_vk_cancel{VK_MULTIPLY};  // 0x6A (Numpad *)

std::atomic<bool> g_pending_ptt_start{false};
std::atomic<bool> g_pending_ptt_stop{false};
std::atomic<bool> g_pending_cancel{false};
std::atomic<bool> g_pending_hud_toggle{false};
std::atomic<bool> g_pending_text_toggle{false};
std::atomic<bool> g_pending_text_submit{false};

std::mutex g_text_mu;
bool g_text_chat_open = false;
std::string g_text_chat_buf;
std::string g_text_chat_target_name;
std::string g_text_chat_target_sig;

leonida::audio::LipSyncAnalyzer g_lipsync;
leonida::audio::SpatialAudioEngine g_audio(g_lipsync);
leonida::hud::HudOverlay g_hud;
leonida::ipc::PipeClient g_pipe;
leonida::world::WorldScanner g_scanner;
leonida::world::NpcActionExecutor g_actions;

std::mutex g_world_mu;
leonida::world::WorldSample g_latest_world;
std::atomic<uint32_t> g_active_speaker_short_id{0};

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
        // Also search slightly backwards for "name" in the same NPC JSON object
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
        emit_luau_event("leonida_alive:config", json);
        break;
    }
    case OP_HUD_STATE_PUSH:
        g_hud.update_from_json(json, true);
        emit_luau_event("leonida_alive:hud_state", json);
        break;
    case OP_NPC_ACTION_CMD: {
        uint32_t h = static_cast<uint32_t>(leonida::json::extract_number(json, "npc_handle", 0));
        uint32_t target_h = static_cast<uint32_t>(leonida::json::extract_number(json, "target_handle", 0));
        std::string sig = leonida::json::extract_string(json, "npc_id", "");
        std::string act = leonida::json::extract_string(json, "action", "nenhuma");
        std::string mood = leonida::json::extract_string(json, "mood", "neutro");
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

char vk_to_ascii(uint32_t vk, bool shift) {
    if (vk >= 'A' && vk <= 'Z') {
        return shift ? static_cast<char>(vk) : static_cast<char>(vk + 32);
    }
    if (vk >= '0' && vk <= '9') {
        if (!shift) return static_cast<char>(vk);
        static const char kShiftedNums[] = ")!@#$%^&*(";
        return kShiftedNums[vk - '0'];
    }
    switch (vk) {
    case VK_SPACE:      return ' ';
    case VK_OEM_COMMA:  return shift ? '<' : ',';
    case VK_OEM_PERIOD: return shift ? '>' : '.';
    case VK_OEM_MINUS:  return shift ? '_' : '-';
    case VK_OEM_2:      return shift ? '?' : '/';
    case VK_OEM_1:      return shift ? ':' : ';';
    case VK_OEM_7:      return shift ? '"' : '\'';
    default:            return 0;
    }
}

void VISE_CALL on_key_event(void*, uint32_t vk_code, int32_t down, uint32_t modifiers) {
    // Handle live typing inside the quick text-chat bar when open
    {
        std::lock_guard<std::mutex> lk(g_text_mu);
        if (g_text_chat_open) {
            if (!down) return;
            if (vk_code == VK_ESCAPE || vk_code == g_vk_text.load(std::memory_order_relaxed)) {
                g_text_chat_open = false;
                g_text_chat_buf.clear();
                g_hud.set_text_chat_state(false, "", "");
                emit_luau_event("leonida_alive:text_input_state", R"({"open":false,"text":""})");
                return;
            }
            if (vk_code == VK_RETURN) {
                g_text_chat_open = false;
                g_pending_text_submit.store(true, std::memory_order_release);
                g_hud.set_text_chat_state(false, "", "");
                return;
            }
            if (vk_code == VK_BACK) {
                while (!g_text_chat_buf.empty()) {
                    unsigned char c = static_cast<unsigned char>(g_text_chat_buf.back());
                    g_text_chat_buf.pop_back();
                    if ((c & 0xC0u) != 0x80u) break;
                }
                g_hud.set_text_chat_state(true, g_text_chat_buf, g_text_chat_target_name);
                return;
            }
            bool shift = (modifiers & VISE_KEY_MOD_SHIFT) != 0;
            char ch = vk_to_ascii(vk_code, shift);
            if (ch != 0 && g_text_chat_buf.size() < 160) {
                g_text_chat_buf.push_back(ch);
                g_hud.set_text_chat_state(true, g_text_chat_buf, g_text_chat_target_name);
            }
            return;
        }
    }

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
    if (cmd == "cancel") {
        g_audio.cancel_all();
        g_pipe.send_frame(leonida::ipc::OP_CANCEL_SPEECH, 0, "{}");
    } else if (cmd == "open_text_chat") {
        g_pending_text_toggle.store(true, std::memory_order_release);
    } else {
        g_pipe.send_frame(leonida::ipc::OP_UI_COMMAND, 0, payload);
    }
}

void VISE_CALL script_fiber_main(void*) {
    g_scanner.init(g_host);
    g_actions.init(g_host);

    auto last_snapshot = std::chrono::steady_clock::now();
    auto last_shoot_event = std::chrono::steady_clock::now() - std::chrono::seconds(15);

    while (!g_shutting_down.load(std::memory_order_relaxed)) {
        if (g_pending_hud_toggle.exchange(false)) {
            emit_luau_event("leonida_alive:toggle_hud", "{}");
        }
        if (g_pending_cancel.exchange(false)) {
            g_audio.cancel_all();
            g_pipe.send_frame(leonida::ipc::OP_CANCEL_SPEECH, 0, "{}");
        }

        auto now = std::chrono::steady_clock::now();
        bool need_snap = (now - last_snapshot >= std::chrono::milliseconds(200)) ||
                         g_pending_ptt_start.load(std::memory_order_relaxed) ||
                         g_pending_text_toggle.load(std::memory_order_relaxed);

        leonida::world::WorldSample world;
        if (need_snap) {
            world = g_scanner.sample();
            {
                std::lock_guard<std::mutex> lk(g_world_mu);
                g_latest_world = world;
            }
            if (now - last_snapshot >= std::chrono::milliseconds(200)) {
                last_snapshot = now;
                g_pipe.send_frame(leonida::ipc::OP_WORLD_SNAPSHOT, 0, g_scanner.build_snapshot_json(world));
            }
            if (world.player_shooting && (now - last_shoot_event >= std::chrono::seconds(12))) {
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

        // Toggle quick text-chat bar (Numpad /)
        if (g_pending_text_toggle.exchange(false)) {
            std::string tname = "Cidadão Próximo";
            std::string tsig;
            if (world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
                tname = world.nearby[world.target_index].display_name;
                tsig  = world.nearby[world.target_index].signature;
            }
            bool now_open = false;
            {
                std::lock_guard<std::mutex> lk(g_text_mu);
                g_text_chat_open = !g_text_chat_open;
                now_open = g_text_chat_open;
                g_text_chat_buf.clear();
                g_text_chat_target_name = tname;
                g_text_chat_target_sig = tsig;
            }
            g_hud.set_text_chat_state(now_open, "", tname);
            std::string ev = std::string("{\"open\":") + (now_open ? "true" : "false") +
                             ",\"target_name\":\"" + leonida::json::escape(tname) +
                             "\",\"target_id\":\"" + leonida::json::escape(tsig) + "\"}";
            emit_luau_event("leonida_alive:toggle_text_chat", ev);
        }

        if (g_pending_text_submit.exchange(false)) {
            std::string txt, sig;
            {
                std::lock_guard<std::mutex> lk(g_text_mu);
                txt = g_text_chat_buf;
                sig = g_text_chat_target_sig;
                g_text_chat_buf.clear();
            }
            if (!txt.empty()) {
                g_audio.cancel_all();
                std::string msg = "{\"text\":\"" + leonida::json::escape(txt) +
                                  "\",\"npc_id\":\"" + leonida::json::escape(sig) + "\"}";
                g_pipe.send_frame(leonida::ipc::OP_TEXT_CHAT, 0, msg);
            }
            emit_luau_event("leonida_alive:text_input_state", R"({"open":false,"text":""})");
        }

        // PTT start (P0 priority: preempts any ambient P2 chatter immediately!)
        if (g_pending_ptt_start.exchange(false)) {
            g_audio.cancel_all();
            std::string payload = "{}";
            std::string tname = "Cidadão Próximo";
            if (world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
                const auto& t = world.nearby[world.target_index];
                tname = t.display_name;
                char buf[384];
                std::snprintf(buf, sizeof(buf),
                    R"({"handle":%u,"signature":"%s","name":"%s","gender":"%s","distance":%.2f,"x":%.2f,"y":%.2f,"z":%.2f})",
                    t.handle.short_id(),
                    t.signature.c_str(),
                    leonida::json::escape(t.display_name).c_str(),
                    t.gender.c_str(),
                    t.distance, t.pos.x, t.pos.y, t.pos.z);
                payload = buf;
            }
            g_hud.set_local_recording(tname);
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
            g_audio.set_spatial_state(world.cam_pos, world.cam_heading_deg, spk_pos, false);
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

    info->size = sizeof(vise_plugin_info_v1);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = VISE_ABI_MINOR;
    info->name    = vise_str_view_t{"Leonida Alive", 13};
    info->version = vise_str_view_t{"1.1.0", 5};
    info->author  = vise_str_view_t{"haruzitz", 8};

    g_audio.init();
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

    vise_log_info("[LeonidaAlive v1.1.0] Carregado (PTT: Numpad 2, HUD: Numpad 3, Chat Texto: Numpad /, Cancelar: Numpad *).");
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
    g_audio.shutdown();
}
