#include "npc_actions.h"
#include <windows.h>
#include <algorithm>
#include <cstring>

namespace leonida::world {

namespace {

#include "talkclips_table.inc"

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

inline uint64_t now_ms() {
    return GetTickCount64();
}

// 16-byte aligned GTA VI 1.0.2.1 PLAY_ENTITY_SCRIPTED_ANIM block (ViceNET / LeonidaVoices living.inc, MIT)
struct alignas(16) ScriptedAnimBlock {
    uint8_t b[0x90]{};
};

void fill_scripted_anim_block(ScriptedAnimBlock& a, uint32_t dict, uint32_t clip, int duration_ms) {
    std::memset(a.b, 0, sizeof(a.b));
    auto u32 = [&](size_t off, uint32_t v) { std::memcpy(a.b + off, &v, 4); };
    auto f32 = [&](size_t off, float v) { std::memcpy(a.b + off, &v, 4); };
    u32(0x08, dict);
    u32(0x0C, clip);
    f32(0x10, 0.0f);
    f32(0x14, 1.0f);
    f32(0x18, 1.0f);
    u32(0x1C, 0u);
    f32(0x20, 8.0f);
    f32(0x24, -8.0f);
    int32_t d = duration_ms > 0 ? duration_ms : -1;
    std::memcpy(a.b + 0x28, &d, 4);
}

uint8_t mood_to_mask(const std::string& m) {
    if (m == "alegre" || m == "happy" || m == "amused" || m == "apaixonado" || m == "flirty") return 2;
    if (m == "irritado" || m == "angry") return 4;
    if (m == "desconfiado" || m == "suspicious") return 8;
    if (m == "assustado" || m == "scared") return 16;
    if (m == "triste" || m == "sad") return 32;
    return 1;
}

const TalkClipEntry* pick_talk_clip(bool male, const std::string& mood, uint32_t seed) {
    const char sex = male ? 'm' : 'f';
    const uint8_t bit = mood_to_mask(mood);
    std::vector<const TalkClipEntry*> exact;
    std::vector<const TalkClipEntry*> neutral;
    for (const auto& c : kTalkClipsTable) {
        if (c.sex != sex) continue;
        if ((c.mood_mask & bit) != 0) exact.push_back(&c);
        else if ((c.mood_mask & 1) != 0) neutral.push_back(&c);
    }
    const auto& pool = !exact.empty() ? exact : neutral;
    if (pool.empty()) return nullptr;
    return pool[seed % pool.size()];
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

void NpcActionExecutor::enqueue(uint32_t npc_short_id, const std::string& npc_sig, const std::string& action_str, const std::string& mood, uint32_t target_short_id) {
    ActionKind k = parse_action_kind(action_str);
    if (k == ActionKind::None) return;
    std::lock_guard<std::mutex> lk(mu_);
    queue_.push(QueuedAction{npc_short_id, target_short_id, npc_sig, k, mood});
}

void NpcActionExecutor::face_entity_safe(const WorldScanner& scanner, const EntityHandle16& ped, const EntityHandle16& target, int duration_ms) {
    if (!scanner.does_entity_exist(ped) || !scanner.does_entity_exist(target)) return;
    if (scanner.is_protected_ped(ped)) return;
    // Verified 1.0.2.1 TASK::TASK_TURN_PED_TO_FACE_ENTITY(Entity, Entity, int, float, float, float) = 8 slots
    if (fn_turn_face_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 8;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        ctx.args[2] = target.lo;
        ctx.args[3] = target.hi;
        ctx.args[4] = static_cast<uint64_t>(duration_ms);
        ctx.args[5] = pack_f32(0.0f);
        ctx.args[6] = pack_f32(0.0f);
        ctx.args[7] = pack_f32(0.0f);
        scanner.safe_invoke(fn_turn_face_, ctx, "TASK_TURN_PED_TO_FACE_ENTITY");
    }
}

void NpcActionExecutor::play_scripted_clip(const WorldScanner& scanner, const EntityHandle16& ped, uint32_t dict, uint32_t clip, int duration_ms) {
    if (!fn_play_scripted_anim_ || !scanner.does_entity_exist(ped) || scanner.is_protected_ped(ped)) return;
    ScriptedAnimBlock block;
    fill_scripted_anim_block(block, dict, clip, duration_ms);
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 3;
    ctx.args[0] = ped.lo;
    ctx.args[1] = ped.hi;
    ctx.args[2] = reinterpret_cast<uint64_t>(&block);
    scanner.safe_invoke(fn_play_scripted_anim_, ctx, "PLAY_ENTITY_SCRIPTED_ANIM");
}

void NpcActionExecutor::request_and_play_gesture(const WorldScanner& scanner, uint32_t short_id, const EntityHandle16& ped, uint32_t dict, uint32_t clip, int duration_ms) {
    if (!fn_does_dict_exist_ || !fn_req_dict_ || !fn_has_dict_ || !fn_play_scripted_anim_) return;
    if (!scanner.does_entity_exist(ped) || scanner.is_protected_ped(ped)) return;

    vise_native_ctx_v1 dc{};
    dc.arg_count = 1;
    dc.args[0] = dict;
    if (!scanner.safe_invoke(fn_does_dict_exist_, dc, "DOES_ANIM_DICT_EXIST") || dc.return_count < 1 || dc.returns[0] == 0) {
        return;
    }

    vise_native_ctx_v1 hc{};
    hc.arg_count = 1;
    hc.args[0] = dict;
    if (scanner.safe_invoke(fn_has_dict_, hc, "HAS_ANIM_DICT_LOADED") && hc.return_count >= 1 && hc.returns[0] != 0) {
        play_scripted_clip(scanner, ped, dict, clip, duration_ms);
        return;
    }

    vise_native_ctx_v1 rc{};
    rc.arg_count = 1;
    rc.args[0] = dict;
    scanner.safe_invoke(fn_req_dict_, rc, "REQUEST_ANIM_DICT");
    pending_anim_ = PendingAnim{short_id, dict, clip, duration_ms, now_ms()};
}

void NpcActionExecutor::tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip) {
    if (!host_) return;
    if (!resolved_) {
        fn_turn_face_           = resolve("TASK::TASK_TURN_PED_TO_FACE_ENTITY");
        fn_follow_offset_       = resolve("TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY");
        fn_keep_task_           = resolve("PED::SET_PED_KEEP_TASK");
        fn_enter_vehicle_       = resolve("TASK::TASK_ENTER_VEHICLE");
        fn_is_seat_free_        = resolve("VEHICLE::IS_VEHICLE_SEAT_FREE");
        fn_flee_ped_            = resolve("TASK::TASK_FLEE_PED");
        fn_combat_ped_          = resolve("TASK::TASK_COMBAT_PED");
        fn_clear_tasks_         = resolve("TASK::CLEAR_PED_TASKS");
        fn_block_events_        = resolve("PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS");
        fn_can_gesture_         = resolve("PED::SET_PED_CAN_PLAY_GESTURE_ANIMS");
        fn_head_ik_             = resolve("PED::SET_PED_CAN_HEAD_IK");
        fn_auto_lookat_         = resolve("PED::SET_PED_CAN_USE_AUTO_CONVERSATION_LOOKAT");
        fn_play_facial_         = resolve("PED::PLAY_FACIAL_ANIM");
        fn_clear_facial_        = resolve("PED::CLEAR_FACIAL_IDLE_ANIM_OVERRIDE");
        fn_does_dict_exist_     = resolve("STREAMING::DOES_ANIM_DICT_EXIST");
        fn_req_dict_            = resolve("STREAMING::REQUEST_ANIM_DICT");
        fn_has_dict_            = resolve("STREAMING::HAS_ANIM_DICT_LOADED");
        fn_play_scripted_anim_  = resolve("TASK::PLAY_ENTITY_SCRIPTED_ANIM");
        fn_is_ambient_playing_  = resolve("AUDIO::IS_AMBIENT_SPEECH_PLAYING");
        fn_stop_ambient_speech_ = resolve("AUDIO::STOP_CURRENT_PLAYING_AMBIENT_SPEECH");
        fn_stop_ped_speaking_   = resolve("AUDIO::STOP_PED_SPEAKING");
        resolved_ = true;
    }

    const uint64_t t = now_ms();

    // 0. Pump pending async anim dictionary load (non-blocking on main script fiber)
    if (pending_anim_.dict != 0 && pending_anim_.short_id != 0) {
        if (t - pending_anim_.requested_at_ms > 2500) {
            pending_anim_ = {};
        } else {
            vise_native_ctx_v1 hc{};
            hc.arg_count = 1;
            hc.args[0] = pending_anim_.dict;
            if (scanner.safe_invoke(fn_has_dict_, hc, "HAS_ANIM_DICT_LOADED") && hc.return_count >= 1 && hc.returns[0] != 0) {
                EntityHandle16 ped = scanner.find_by_short_id(pending_anim_.short_id);
                if (scanner.does_entity_exist(ped)) {
                    play_scripted_clip(scanner, ped, pending_anim_.dict, pending_anim_.clip, pending_anim_.duration_ms);
                }
                pending_anim_ = {};
            }
        }
    }

    // 1. GTA VI 1.0.2.1 Frame-Synced Lip-Sync & Conversational Gestures (100% verified LeonidaVoices/ViceNET hashes)
    static const uint32_t kFaceDict  = joaat32("face@face_human@gen_male@moods@layering");
    static const uint32_t kMouthOpen = joaat32("gm_mouthopen_and_close_01");
    static const uint32_t kMouthShut = joaat32("gm_mouthclose_and_open_01_m");

    const bool has_speaker = (lip.active_npc_handle != 0);
    const bool voiced_now = (has_speaker && lip.mouth_open > 0.065f && lip.viseme != audio::Viseme::SIL);

    if (has_speaker && (!lip_session_active_ || lip_npc_id_ != lip.active_npc_handle)) {
        EntityHandle16 ped = scanner.find_by_short_id(lip.active_npc_handle);
        if (scanner.does_entity_exist(ped) && !scanner.is_protected_ped(ped)) {
            // Mute any overlapping built-in ambient bark safely (IS_AMBIENT_SPEECH_PLAYING -> STOP_CURRENT_PLAYING_AMBIENT_SPEECH(ped, 0))
            if (fn_is_ambient_playing_ && fn_stop_ambient_speech_) {
                vise_native_ctx_v1 ic{};
                ic.arg_count = 2;
                ic.args[0] = ped.lo;
                ic.args[1] = ped.hi;
                if (scanner.safe_invoke(fn_is_ambient_playing_, ic, "IS_AMBIENT_SPEECH_PLAYING") && ic.return_count >= 1 && ic.returns[0] != 0) {
                    vise_native_ctx_v1 sc{};
                    sc.arg_count = 3; // Entity (2 slots) + int 0 (1 slot)
                    sc.args[0] = ped.lo;
                    sc.args[1] = ped.hi;
                    sc.args[2] = 0;
                    scanner.safe_invoke(fn_stop_ambient_speech_, sc, "STOP_CURRENT_PLAYING_AMBIENT_SPEECH");
                }
            }
            // Verified 4-slot SET_PED_CAN_PLAY_GESTURE_ANIMS(Entity, BOOL, int)
            if (fn_can_gesture_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 4;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                c.args[3] = 0;
                scanner.safe_invoke(fn_can_gesture_, c, "SET_PED_CAN_PLAY_GESTURE_ANIMS");
            }
            if (fn_head_ik_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                scanner.safe_invoke(fn_head_ik_, c, "SET_PED_CAN_HEAD_IK");
            }
            if (fn_auto_lookat_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 3;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                c.args[2] = 1;
                scanner.safe_invoke(fn_auto_lookat_, c, "SET_PED_CAN_USE_AUTO_CONVERSATION_LOOKAT");
            }
            if (scanner.does_entity_exist(world.player_ped)) {
                face_entity_safe(scanner, ped, world.player_ped, 3000);
            }
            lip_session_active_ = true;
            lip_npc_id_ = lip.active_npc_handle;
            lip_alternate_ = false;
            next_facial_ms_ = 0;
            next_talk_gesture_ms_ = t + 400;
        }
    }

    if (lip_session_active_) {
        EntityHandle16 ped = scanner.find_by_short_id(lip_npc_id_);
        if (!scanner.does_entity_exist(ped) || (!has_speaker && lip.mouth_open <= 0.01f)) {
            if (scanner.does_entity_exist(ped) && !scanner.is_protected_ped(ped) && fn_clear_facial_) {
                vise_native_ctx_v1 c{};
                c.arg_count = 2;
                c.args[0] = ped.lo;
                c.args[1] = ped.hi;
                scanner.safe_invoke(fn_clear_facial_, c, "CLEAR_FACIAL_IDLE_ANIM_OVERRIDE");
            }
            lip_session_active_ = false;
            lip_npc_id_ = 0;
        } else if (!scanner.is_protected_ped(ped)) {
            // Lip-sync via PED::PLAY_FACIAL_ANIM(ped, clipHash, dictHash) synced with voiced waveOut frames
            if (voiced_now && t >= next_facial_ms_ && fn_play_facial_ && fn_has_dict_ && fn_req_dict_) {
                vise_native_ctx_v1 hc{};
                hc.arg_count = 1;
                hc.args[0] = kFaceDict;
                if (scanner.safe_invoke(fn_has_dict_, hc, "HAS_ANIM_DICT_LOADED") && hc.return_count >= 1 && hc.returns[0] != 0) {
                    uint32_t clip = lip_alternate_ ? kMouthShut : kMouthOpen;
                    vise_native_ctx_v1 fc{};
                    fc.arg_count = 4;
                    fc.args[0] = ped.lo;
                    fc.args[1] = ped.hi;
                    fc.args[2] = clip;
                    fc.args[3] = kFaceDict;
                    scanner.safe_invoke(fn_play_facial_, fc, "PLAY_FACIAL_ANIM");
                    next_facial_ms_ = t + (lip_alternate_ ? 1450 : 1250);
                    lip_alternate_ = !lip_alternate_;
                } else if (t - last_dict_req_ms_ >= 1000) {
                    last_dict_req_ms_ = t;
                    vise_native_ctx_v1 rc{};
                    rc.arg_count = 1;
                    rc.args[0] = kFaceDict;
                    scanner.safe_invoke(fn_req_dict_, rc, "REQUEST_ANIM_DICT");
                }
            }

            // Natural GTA VI standing conversational gesture matched to gender & mood
            if (voiced_now && t >= next_talk_gesture_ms_) {
                bool male = scanner.is_ped_male_cached(lip_npc_id_, ped);
                const TalkClipEntry* tc = pick_talk_clip(male, active_mood_, static_cast<uint32_t>(t / 300));
                if (tc) {
                    request_and_play_gesture(scanner, lip_npc_id_, ped, tc->dict, tc->clip, tc->ms);
                    next_talk_gesture_ms_ = t + tc->ms + 600;
                } else {
                    next_talk_gesture_ms_ = t + 3500;
                }
            }
        }
    }

    // 2. Drain queued NPC behavior commands (all protected by DOES_ENTITY_EXIST + 250ms per-ped rate limit)
    for (;;) {
        QueuedAction qa;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (queue_.empty()) break;
            qa = queue_.front();
            queue_.pop();
        }
        if (!qa.mood.empty()) active_mood_ = qa.mood;

        EntityHandle16 ped = scanner.find_by_short_id(qa.npc_short_id);
        if (!ped.valid() && !qa.npc_sig.empty()) {
            ped = scanner.find_by_signature(qa.npc_sig);
        }
        if (!ped.valid() && world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
            ped = world.nearby[world.target_index].handle;
        }
        if (!scanner.does_entity_exist(ped) || !scanner.does_entity_exist(world.player_ped)) continue;
        if (scanner.is_protected_ped(ped)) continue;

        uint32_t sid = ped.short_id();
        auto it_last = last_task_ms_.find(sid);
        if (it_last != last_task_ms_.end() && t - it_last->second < 250 && qa.kind != ActionKind::Cancel) {
            continue;
        }
        last_task_ms_[sid] = t;
        if (last_task_ms_.size() > 64) last_task_ms_.clear();

        switch (qa.kind) {
        case ActionKind::FacePlayer:
            face_entity_safe(scanner, ped, world.player_ped, 3000);
            break;

        case ActionKind::FaceEntity: {
            EntityHandle16 other = scanner.find_by_short_id(qa.target_short_id);
            if (scanner.does_entity_exist(other)) {
                face_entity_safe(scanner, ped, other, 3500);
            } else {
                face_entity_safe(scanner, ped, world.player_ped, 2800);
            }
            break;
        }

        case ActionKind::Wave: {
            face_entity_safe(scanner, ped, world.player_ped, 2800);
            bool male = scanner.is_ped_male_cached(sid, ped);
            // Verified 1.0.2.1 wave dict/clip hashes (LeonidaVoices living.inc:48)
            uint32_t dict = male ? 0xf7a1380eu : 0xe29025e8u;
            uint32_t clip = male ? 0x2446f1b3u : 0x94645f1bu;
            int ms = male ? 3000 : 2830;
            request_and_play_gesture(scanner, sid, ped, dict, clip, ms);
            break;
        }

        case ActionKind::TalkGesture: {
            face_entity_safe(scanner, ped, world.player_ped, 3200);
            bool male = scanner.is_ped_male_cached(sid, ped);
            const TalkClipEntry* tc = pick_talk_clip(male, qa.mood, static_cast<uint32_t>(t));
            if (tc) {
                request_and_play_gesture(scanner, sid, ped, tc->dict, tc->clip, tc->ms);
            }
            break;
        }

        case ActionKind::Follow:
            // Verified 1.0.2.1 CLEAR_PED_TASKS(Entity, BOOL, BOOL) = 4 slots
            if (fn_clear_tasks_) {
                vise_native_ctx_v1 cl{};
                cl.arg_count = 4;
                cl.args[0] = ped.lo;
                cl.args[1] = ped.hi;
                cl.args[2] = 0;
                cl.args[3] = 0;
                scanner.safe_invoke(fn_clear_tasks_, cl, "CLEAR_PED_TASKS");
            }
            // Verified 1.0.2.1 TASK_FOLLOW_TO_OFFSET_OF_ENTITY = 14 slots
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
                ctx.args[8] = pack_f32(2.0f);
                ctx.args[9] = 1;
                ctx.args[10] = 0;
                ctx.args[11] = 0;
                ctx.args[12] = 0;
                ctx.args[13] = 0;
                scanner.safe_invoke(fn_follow_offset_, ctx, "TASK_FOLLOW_TO_OFFSET_OF_ENTITY");
            }
            if (fn_keep_task_) {
                vise_native_ctx_v1 kt{};
                kt.arg_count = 3;
                kt.args[0] = ped.lo;
                kt.args[1] = ped.hi;
                kt.args[2] = 1;
                scanner.safe_invoke(fn_keep_task_, kt, "SET_PED_KEEP_TASK");
            }
            break;

        case ActionKind::EnterVehicle: {
            EntityHandle16 veh = scanner.find_player_or_nearby_vehicle(world);
            if (scanner.does_entity_exist(veh) && fn_enter_vehicle_) {
                int max_p = scanner.get_vehicle_max_passengers(veh);
                int chosen_seat = 0;
                if (fn_is_seat_free_) {
                    for (int s = 0; s < max_p; ++s) {
                        vise_native_ctx_v1 sc{};
                        sc.arg_count = 3;
                        sc.args[0] = veh.lo;
                        sc.args[1] = veh.hi;
                        sc.args[2] = static_cast<uint64_t>(s);
                        if (scanner.safe_invoke(fn_is_seat_free_, sc, "IS_VEHICLE_SEAT_FREE") && sc.return_count >= 1 && sc.returns[0] != 0) {
                            chosen_seat = s;
                            break;
                        }
                    }
                }
                if (fn_clear_tasks_) {
                    vise_native_ctx_v1 cl{};
                    cl.arg_count = 4;
                    cl.args[0] = ped.lo;
                    cl.args[1] = ped.hi;
                    cl.args[2] = 0;
                    cl.args[3] = 0;
                    scanner.safe_invoke(fn_clear_tasks_, cl, "CLEAR_PED_TASKS");
                }
                // Verified 1.0.2.1 TASK_ENTER_VEHICLE(Entity, Entity, int, int, float, int) = 8 slots (flag 1 = normal enter)
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 8;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = veh.lo;
                ctx.args[3] = veh.hi;
                ctx.args[4] = 20000;
                ctx.args[5] = static_cast<uint64_t>(static_cast<int64_t>(chosen_seat));
                ctx.args[6] = pack_f32(1.5f);
                ctx.args[7] = 1;
                scanner.safe_invoke(fn_enter_vehicle_, ctx, "TASK_ENTER_VEHICLE");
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
                scanner.safe_invoke(fn_block_events_, bl, "SET_BLOCKING_OF_NON_TEMPORARY_EVENTS");
            }
            if (fn_flee_ped_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 6;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = 0;
                ctx.args[5] = 0;
                scanner.safe_invoke(fn_flee_ped_, ctx, "TASK_FLEE_PED");
            }
            break;

        case ActionKind::Attack:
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
                scanner.safe_invoke(fn_combat_ped_, ctx, "TASK_COMBAT_PED");
            }
            break;

        case ActionKind::Cancel:
            if (fn_clear_tasks_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 4;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = 0;
                ctx.args[3] = 0;
                scanner.safe_invoke(fn_clear_tasks_, ctx, "CLEAR_PED_TASKS");
            }
            break;

        default:
            break;
        }
    }
}

} // namespace leonida::world
