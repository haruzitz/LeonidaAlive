#pragma once
#include "../third_party/vise/vise.h"
#include "lipsync.h"
#include "world_scanner.h"
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>

namespace leonida::world {

enum class ActionKind {
    None,
    FacePlayer,
    FaceEntity,
    Follow,
    EnterVehicle,
    Attack,
    Flee,
    Wave,
    TalkGesture,
    Cancel
};

struct QueuedAction {
    uint32_t npc_short_id = 0;
    uint32_t target_short_id = 0;
    std::string npc_sig;
    ActionKind kind = ActionKind::None;
    std::string mood;
};

ActionKind parse_action_kind(const std::string& s);

// State-machine executor for aligned NPC actions & real-time GTA VI 1.0.2.1 facial/gesture lip-sync.
class NpcActionExecutor {
public:
    void init(const vise_host_api_v1* host);
    void enqueue(uint32_t npc_short_id, const std::string& npc_sig, const std::string& action_str, const std::string& mood, uint32_t target_short_id = 0);
    void tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip);

private:
    bool invoke(uint64_t hash, vise_native_ctx_v1& ctx) const;
    uint64_t resolve(const char* name);
    void face_and_look(const EntityHandle16& ped, const EntityHandle16& target, int duration_ms);

    const vise_host_api_v1* host_ = nullptr;
    bool resolved_ = false;
    uint64_t fn_turn_face_ = 0;
    uint64_t fn_look_at_ = 0;
    uint64_t fn_follow_offset_ = 0;
    uint64_t fn_enter_vehicle_ = 0;
    uint64_t fn_is_seat_free_ = 0;
    uint64_t fn_flee_ped_ = 0;
    uint64_t fn_combat_ped_ = 0;
    uint64_t fn_clear_tasks_ = 0;
    uint64_t fn_block_events_ = 0;
    uint64_t fn_scenario_hash_ = 0;
    uint64_t fn_can_gesture_ = 0;
    uint64_t fn_auto_lookat_ = 0;
    uint64_t fn_apply_speech_gestures_ = 0;
    uint64_t fn_reset_gestures_ = 0;
    uint64_t fn_clear_facial_ = 0;
    uint64_t fn_stop_ped_speaking_ = 0;
    uint64_t fn_stop_ambient_speech_ = 0;
    uint64_t fn_play_ambient_speech_ = 0;

    std::mutex mu_;
    std::queue<QueuedAction> queue_;
    bool lip_session_active_ = false;
    bool syllable_open_ = false;
    uint32_t lip_npc_id_ = 0;
    int lip_look_refresh_ticks_ = 0;
};

} // namespace leonida::world
