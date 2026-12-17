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
} // namespace

ActionKind parse_action_kind(const std::string& s) {
    if (s == "face_player") return ActionKind::FacePlayer;
    if (s == "follow" || s == "seguir") return ActionKind::Follow;
    if (s == "enter_vehicle" || s == "entrar_carro") return ActionKind::EnterVehicle;
    if (s == "attack" || s == "atacar") return ActionKind::Attack;
    if (s == "flee" || s == "fugir") return ActionKind::Flee;
    if (s == "wave" || s == "acenar") return ActionKind::Wave;
    if (s == "talk_gesture") return ActionKind::TalkGesture;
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

void NpcActionExecutor::enqueue(uint32_t npc_short_id, const std::string& action_str, const std::string& mood) {
    ActionKind k = parse_action_kind(action_str);
    if (k == ActionKind::None) return;
    std::lock_guard<std::mutex> lk(mu_);
    queue_.push(QueuedAction{npc_short_id, k, mood});
}

void NpcActionExecutor::tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip) {
    if (!host_) return;
    if (!resolved_) {
        fn_turn_face_     = resolve("TASK::TASK_TURN_PED_TO_FACE_ENTITY");
        fn_follow_offset_ = resolve("TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY");
        fn_combat_ped_    = resolve("TASK::TASK_COMBAT_PED");
        fn_clear_tasks_   = resolve("TASK::CLEAR_PED_TASKS");
        fn_play_facial_   = resolve("PED::PLAY_FACIAL_ANIM");
        resolved_ = true;
    }

    // 1. Apply Lip-Sync facial animation cleanly when mouth opens/closes
    bool want_lip = (lip.mouth_open > 0.08f && lip.active_npc_handle != 0);
    if (want_lip && !lip_active_) {
        EntityHandle16 ped = scanner.find_by_short_id(lip.active_npc_handle);
        if (ped.valid() && fn_play_facial_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 4;
            ctx.args[0] = ped.lo;
            ctx.args[1] = ped.hi;
            ctx.args[2] = reinterpret_cast<uint64_t>("mood_talking_1");
            ctx.args[3] = reinterpret_cast<uint64_t>("facials@gen_male@base");
            invoke(fn_play_facial_, ctx);
            lip_active_ = true;
            lip_npc_id_ = lip.active_npc_handle;
        }
    } else if (!want_lip && lip_active_) {
        EntityHandle16 ped = scanner.find_by_short_id(lip_npc_id_);
        if (ped.valid() && fn_play_facial_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 4;
            ctx.args[0] = ped.lo;
            ctx.args[1] = ped.hi;
            ctx.args[2] = reinterpret_cast<uint64_t>("mood_normal_1");
            ctx.args[3] = reinterpret_cast<uint64_t>("facials@gen_male@base");
            invoke(fn_play_facial_, ctx);
        }
        lip_active_ = false;
        lip_npc_id_ = 0;
    }

    // 2. Drain queued NPC behavior commands (aligned without teleport jitter)
    for (;;) {
        QueuedAction qa;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (queue_.empty()) break;
            qa = queue_.front();
            queue_.pop();
        }
        EntityHandle16 ped = scanner.find_by_short_id(qa.npc_short_id);
        if (!ped.valid() && world.target_index >= 0 && world.target_index < static_cast<int>(world.nearby.size())) {
            ped = world.nearby[world.target_index].handle;
        }
        if (!ped.valid() || !world.player_ped.valid()) continue;

        switch (qa.kind) {
        case ActionKind::FacePlayer:
        case ActionKind::TalkGesture:
        case ActionKind::Wave:
            if (fn_turn_face_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 6;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = 2500;
                ctx.args[5] = 0;
                invoke(fn_turn_face_, ctx);
            }
            break;
        case ActionKind::Follow:
            if (fn_follow_offset_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 13;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = pack_f32(1.2f);
                ctx.args[5] = pack_f32(-1.6f);
                ctx.args[6] = pack_f32(0.0f);
                ctx.args[7] = pack_f32(1.5f);
                ctx.args[8] = static_cast<uint64_t>(-1);
                ctx.args[9] = pack_f32(2.0f);
                ctx.args[10] = 1;
                ctx.args[11] = 0;
                ctx.args[12] = 0;
                invoke(fn_follow_offset_, ctx);
            }
            break;
        case ActionKind::Attack:
            if (fn_combat_ped_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 6;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                ctx.args[2] = world.player_ped.lo;
                ctx.args[3] = world.player_ped.hi;
                ctx.args[4] = 0;
                ctx.args[5] = 16;
                invoke(fn_combat_ped_, ctx);
            }
            break;
        case ActionKind::Cancel:
            if (fn_clear_tasks_) {
                vise_native_ctx_v1 ctx{};
                ctx.arg_count = 2;
                ctx.args[0] = ped.lo;
                ctx.args[1] = ped.hi;
                invoke(fn_clear_tasks_, ctx);
            }
            break;
        default:
            break;
        }
    }
}

} // namespace leonida::world
