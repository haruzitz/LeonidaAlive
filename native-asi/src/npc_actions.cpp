#include "npc_actions.h"
#include <cstring>

namespace leonida::world {

namespace {
inline vise_str_view_t sv(const char* s) {
    return vise_str_view_t{s, s ? std::strlen(s) : 0};
}
inline uint64_t pack_f32(float v) {
    uint64_t slot = 0;
    std::memcpy(&slot, &v, sizeof(float));
    return slot;
}
inline void pack_v3(uint64_t* dst2, float x, float y, float z) {
    uint8_t b0[8]{};
    uint8_t b1[8]{};
    std::memcpy(b0, &x, 4);
    std::memcpy(b0 + 4, &y, 4);
    std::memcpy(b1, &z, 4);
    std::memcpy(&dst2[0], b0, 8);
    std::memcpy(&dst2[1], b1, 8);
}

// Builds GTA VI 1.0.2.1 sbuf-aligned speech struct (address 8 bytes past 16-byte boundary, verified in ober_voice.luau)
void trigger_ped_speech_context(
    uint64_t fn_play_speech,
    const vise_host_api_v1* host,
    const EntityHandle16& ped,
    const EntityHandle16& listener,
    uint32_t context_hash
) {
    if (!fn_play_speech || !host || !host->invoke_native || !ped.valid()) return;
    alignas(16) uint8_t raw[0xA0]{};
    uint8_t* sbuf = raw + 8; // 8 bytes past 16-byte boundary per VISE ABI 1.1 sbuf contract
    auto write32 = [&](size_t off, uint32_t val) {
        std::memcpy(sbuf + off, &val, 4);
    };
    write32(0x08, context_hash);
    write32(0x10, 0xFFFFFFFFu);
    write32(0x14, 0xA7D938A5u); // SPEECH_PARAMS_BEAT
    write32(0x1C, 4u);
    write32(0x20, 2u);
    write32(0x34, 2u);
    write32(0x38, 2u);
    sbuf[0x3C] = 1;
    sbuf[0x3D] = 1;
    sbuf[0x3E] = 1;
    if (listener.valid()) {
        std::memcpy(sbuf + 0x24, &listener.lo, 8);
        std::memcpy(sbuf + 0x2C, &listener.hi, 8);
    }

    vise_native_ctx_v1 ctx{};
    ctx.size = sizeof(vise_native_ctx_v1);
    ctx.arg_count = 3;
    ctx.args[0] = ped.lo;
    ctx.args[1] = ped.hi;
    ctx.args[2] = reinterpret_cast<uint64_t>(sbuf);
    host->invoke_native(host->ctx, fn_play_speech, &ctx);
}
} // namespace

ActionKind parse_action_kind(const std::string& s) {
    if (s == "face_player") return ActionKind::FacePlayer;
    if (s == "face_entity" || s == "virar_para") return ActionKind::FaceEntity;
    if (s == "follow" || s == "seguir") return ActionKind::Follow;
    if (s == "enter_vehicle" || s == "entrar_carro") return ActionKind::EnterVehicle;
    if (s == "attack" || s == "atacar") return ActionKind::Attack;
    if (s == "flee" || s == "fugir") return ActionKind::Flee;
    if (s == "wave" || s == "acenar") return ActionKind::Wave;
    if (s == "talk_gesture" || s == "gesticular") return ActionKind::TalkGesture;
    if (s == "cancel" || s == "dispensar") return ActionKind::Cancel;
    return ActionKind::None;
}

void NpcActionExecutor::init(const vise_host_api_v1* host) {
    host_ = host;
    resolved_ = false;
}

uint64_t NpcActionExecutor::resolve(const char* name) {
    if (!host_ || !host_->resolve_native_name) return 0;
    uint64_t h = 0;
    if (host_->resolve_native_name(host_->ctx, sv(name), &h) == VISE_OK) return h;
    return 0;
}

bool NpcActionExecutor::invoke(uint64_t hash, vise_native_ctx_v1& ctx) const {
    if (!host_ || !host_->invoke_native || hash == 0) return false;
    ctx.size = sizeof(vise_native_ctx_v1);
    return host_->invoke_native(host_->ctx, hash, &ctx) == VISE_OK;
}

void NpcActionExecutor::enqueue(uint32_t npc_short_id, const std::string& npc_sig, const std::string& action_str, const std::string& mood, uint32_t target_short_id) {
    ActionKind k = parse_action_kind(action_str);
    if (k == ActionKind::None) return;
    std::lock_guard<std::mutex> lk(mu_);
    queue_.push(QueuedAction{npc_short_id, target_short_id, npc_sig, k, mood});
}

void NpcActionExecutor::face_and_look(const EntityHandle16& ped, const EntityHandle16& target, int duration_ms) {
    if (!ped.valid() || !target.valid()) return;
    // Verified 1.0.2.1 TASK::TASK_TURN_PED_TO_FACE_ENTITY: h,h,i32,_,f32,_-> (8 slots)
    if (fn_turn_face_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 8;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        ctx.args[2] = target.lo;
        ctx.args[3] = target.hi;
        ctx.args[4] = static_cast<uint64_t>(duration_ms);
        ctx.args[5] = 0;
        ctx.args[6] = pack_f32(0.0f);
        ctx.args[7] = 0;
        invoke(fn_turn_face_, ctx);
    }
    // Verified 1.0.2.1 TASK::TASK_LOOK_AT_ENTITY: h,u64,u64,i32,b,i32,u64-> (8 slots)
    if (fn_look_at_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 8;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        ctx.args[2] = target.lo;
        ctx.args[3] = target.hi;
        ctx.args[4] = static_cast<uint64_t>(duration_ms + 1500);
        ctx.args[5] = 1;
        ctx.args[6] = 2048;
        ctx.args[7] = 3;
        invoke(fn_look_at_, ctx);
    }
}

void NpcActionExecutor::tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip) {
    if (!host_) return;
    if (!resolved_) {
        fn_turn_face_             = resolve("TASK::TASK_TURN_PED_TO_FACE_ENTITY");
        fn_look_at_               = resolve("TASK::TASK_LOOK_AT_ENTITY");
        fn_follow_offset_         = resolve("TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY");
        fn_enter_vehicle_         = resolve("TASK::TASK_ENTER_VEHICLE");
        fn_is_seat_free_          = resolve("VEHICLE::IS_VEHICLE_SEAT_FREE");
        fn_flee_ped_              = resolve("TASK::TASK_FLEE_PED");
        fn_combat_ped_            = resolve("TASK::TASK_COMBAT_PED");
        fn_clear_tasks_           = resolve("TASK::CLEAR_PED_TASKS");
        fn_block_events_          = resolve("PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS");
        fn_scenario_hash_         = resolve("TASK::TASK_START_SCENARIO_IN_PLACE_HASH");
        fn_can_gesture_           = resolve("PED::SET_PED_CAN_PLAY_GESTURE_ANIMS");
        fn_auto_lookat_           = resolve("PED::SET_PED_CAN_USE_AUTO_CONVERSATION_LOOKAT");
        fn_apply_speech_gestures_ = resolve("PED::_PED_APPLY_SPEECH_GESTURES");
        fn_reset_gestures_        = resolve("PED::_RESET_PED_GESTURE_ANIMS");
        fn_clear_facial_          = resolve("PED::CLEAR_FACIAL_IDLE_ANIM_OVERRIDE");
        fn_stop_ped_speaking_     = resolve("AUDIO::STOP_PED_SPEAKING");
        fn_stop_ambient_speech_   = resolve("AUDIO::STOP_CURRENT_PLAYING_AMBIENT_SPEECH");
        fn_play_ambient_speech_   = resolve("AUDIO::PLAY_PED_AMBIENT_SPEECH_NATIVE");
        resolved_ = true;
    }

    // 1. GTA VI 1.0.2.1 Frame-Synced Lip-Sync & Conversational Gestures (ZERO legacy GTA V dict strings!)
    const bool has_speaker = (lip.active_npc_handle != 0);
    const bool syllable_now = (has_speaker && lip.mouth_open > 0.075f && lip.viseme != audio::Viseme::SIL);

    if (has_speaker && (!lip_session_active_ || lip_npc_id_ != lip.active_npc_handle)) {
        EntityHandle16 ped = scanner.find_by_short_id(lip.active_npc_handle);
        if (ped.valid()) {
            // Suppress random ambient English voice barks while our 3D neural TTS speaks
            if (fn_stop_ambient_speech_) {
                vise_native_ctx_v1 c{};
                invoke(fn_stop_ambient_speech_, c);
            }
            if (fn_stop_ped_speaking_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                invoke(fn_stop_ped_speaking_, c);
            }
            if (fn_can_gesture_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                invoke(fn_can_gesture_, c);
            }
            if (fn_auto_lookat_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                invoke(fn_auto_lookat_, c);
            }
            if (world.player_ped.valid()) {
                face_and_look(ped, world.player_ped, 2200);
            }
            lip_session_active_ = true;
            lip_npc_id_ = lip.active_npc_handle;
            lip_look_refresh_ticks_ = 0;
        }
    }

    if (lip_session_active_) {
        EntityHandle16 ped = scanner.find_by_short_id(lip_npc_id_);
        if (!ped.valid() || (!has_speaker && lip.mouth_open <= 0.01f)) {
            if (ped.valid()) {
                if (fn_stop_ped_speaking_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 3;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    c.args[2] = 0;
                    invoke(fn_stop_ped_speaking_, c);
                }
                if (fn_clear_facial_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 2;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    invoke(fn_clear_facial_, c);
                }
                if (fn_reset_gestures_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 2;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    invoke(fn_reset_gestures_, c);
                }
            }
            lip_session_active_ = false;
            syllable_open_ = false;
            lip_npc_id_ = 0;
        } else {
            // Pulse GTA VI speech-gesture / facial rig in exact rhythm with hardware waveOut syllable bursts
            if (syllable_now && !syllable_open_) {
                syllable_open_ = true;
                if (fn_apply_speech_gestures_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 4;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    c.args[2] = 0;
                    c.args[3] = 1;
                    invoke(fn_apply_speech_gestures_, c);
                }
            } else if (!syllable_now && syllable_open_) {
                syllable_open_ = false;
                if (fn_clear_facial_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 2;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    invoke(fn_clear_facial_, c);
                }
            }

            if (++lip_look_refresh_ticks_ >= 90 && world.player_ped.valid()) {
                lip_look_refresh_ticks_ = 0;
                if (fn_look_at_) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 8;
                    c.args[0] = ped.lo;
                    c.args[1] = ped.hi;
                    c.args[2] = world.player_ped.lo;
                    c.args[3] = world.player_ped.hi;
                    c.args[4] = 2000;
                    c.args[5] = 1;
                    c.args[6] = 2048;
                    c.args[7] = 3;
                    invoke(fn_look_at_, c);
                }
            }
        }
    }

    // 2. Drain queued NPC behavior commands (100% binary-verified GTA VI 1.0.2.1 signatures)
    for (;;) {
        QueuedAction qa;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (queue_.empty()) break;
            qa = queue_.front();
            queue_.pop();
        }
        EntityHandle16 ped = scanner.find_by_short_id(qa.npc_short_id);
        if (!ped.valid() && !qa.npc_sig.empty()) {
            ped = scanner.find_by_signature(qa.npc_sig);
        }
        if (!ped.valid() && world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
            ped = world.nearby[world.target_index].handle;
        }
        if (!ped.valid() || !world.player_ped.valid()) continue;

        switch (qa.kind) {
        case ActionKind::FacePlayer:
            face_and_look(ped, world.player_ped, 2800);
            break;

        case ActionKind::FaceEntity: {
            EntityHandle16 other = scanner.find_by_short_id(qa.target_short_id);
            if (other.valid()) {
                face_and_look(ped, other, 3500);
            } else {
                face_and_look(ped, world.player_ped, 2800);
            }
            break;
        }

        case ActionKind::Wave:
            face_and_look(ped, world.player_ped, 2600);
            if (fn_can_gesture_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                invoke(fn_can_gesture_, c);
            }
            if (!lip_session_active_) {
                // FARE_GREET = 0x9C023ECA triggers natural greeting gesture when not currently speaking TTS
                trigger_ped_speech_context(fn_play_ambient_speech_, host_, ped, world.player_ped, 0x9C023ECAu);
            } else if (fn_apply_speech_gestures_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 4;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 0;
                c.args[3] = 1;
                invoke(fn_apply_speech_gestures_, c);
            }
            break;

        case ActionKind::TalkGesture:
            face_and_look(ped, world.player_ped, 3200);
            if (fn_can_gesture_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                invoke(fn_can_gesture_, c);
            }
            if (fn_apply_speech_gestures_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 4;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 0;
                c.args[3] = 1;
                invoke(fn_apply_speech_gestures_, c);
            }
            break;

        case ActionKind::Follow:
            // Verified 1.0.2.1 TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY: h,h,v3,f32,i32,f32,b,b,b,b,b-> (14 slots)
            if (fn_follow_offset_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 14;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                pack_v3(&ctx.args[4], 1.2f, -1.6f, 0.0f);
                ctx.args[6] = pack_f32(1.5f);
                ctx.args[7] = static_cast<uint64_t>(-1);
                ctx.args[8] = pack_f32(2.2f);
                ctx.args[9] = 1;
                ctx.args[10] = 0;
                ctx.args[11] = 0;
                ctx.args[12] = 0;
                ctx.args[13] = 0;
                invoke(fn_follow_offset_, ctx);
            }
            break;

        case ActionKind::EnterVehicle: {
            EntityHandle16 veh = scanner.find_player_or_nearby_vehicle(world);
            if (veh.valid() && fn_enter_vehicle_) {
                int chosen_seat = 0; // Front right passenger default
                if (fn_is_seat_free_) {
                    static constexpr int kSeats[3] = {0, 2, 1};
                    for (int s : kSeats) {
                        vise_native_ctx_v1 sc{};
                        sc.arg_count = 3;
                        sc.args[0] = veh.lo;
                        sc.args[1] = veh.hi;
                        sc.args[2] = static_cast<uint64_t>(s);
                        if (invoke(fn_is_seat_free_, sc) && sc.return_count >= 1 && sc.returns[0] != 0) {
                            chosen_seat = s;
                            break;
                        }
                    }
                }
                if (fn_clear_tasks_) {
                    vise_native_ctx_v1 cl{};
                    cl.arg_count = 3;
                    cl.args[0] = ped.lo;
                    cl.args[1] = ped.hi;
                    cl.args[2] = 0;
                    invoke(fn_clear_tasks_, cl);
                }
                // Verified 1.0.2.1 TASK::TASK_ENTER_VEHICLE: h,h,i32,i32,f32,i32-> (8 slots, ober_ride.luau:867)
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 8;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = veh.lo;
                ctx.args[3] = veh.hi;
                ctx.args[4] = 30000;
                ctx.args[5] = static_cast<uint64_t>(static_cast<int64_t>(chosen_seat));
                ctx.args[6] = pack_f32(1.25f);
                ctx.args[7] = 0;
                invoke(fn_enter_vehicle_, ctx);
            }
            break;
        }

        case ActionKind::Flee:
            if (fn_block_events_) {
                vise_native_ctx_v1 bl{};
                bl.arg_count = 3;
                bl.args[0] = ped.lo;
                bl.args[1] = ped.hi;
                bl.args[2] = 0;
                invoke(fn_block_events_, bl);
            }
            // Verified 1.0.2.1 TASK::TASK_FLEE_PED: h,h,i32,u64-> (6 slots, npc_director.luau:467)
            if (fn_flee_ped_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 6;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = 0;
                ctx.args[5] = 0;
                invoke(fn_flee_ped_, ctx);
            }
            break;

        case ActionKind::Attack:
            // Verified 1.0.2.1 TASK::TASK_COMBAT_PED: h,h,u32,i32,i32,i32-> (8 slots, npc_director.luau:445)
            if (fn_combat_ped_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 8;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = 0;
                ctx.args[5] = 16;
                ctx.args[6] = 0;
                ctx.args[7] = 0;
                invoke(fn_combat_ped_, ctx);
            }
            break;

        case ActionKind::Cancel:
            // Verified 1.0.2.1 TASK::CLEAR_PED_TASKS: h,b-> (3 slots, ober_board.luau:210)
            if (fn_clear_tasks_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 3;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = 0;
                invoke(fn_clear_tasks_, ctx);
            }
            break;

        default:
            break;
        }
    }
}

} // namespace leonida::world
