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
    ActionKind kind = ActionKind::None;
    std::string mood;
};

ActionKind parse_action_kind(const std::string& s);

// State-machine executor for aligned NPC actions & real-time facial lip-sync on the VISE script fiber.
class NpcActionExecutor {
public:
    void init(const vise_host_api_v1* host);
    void enqueue(uint32_t npc_short_id, const std::string& action_str, const std::string& mood);
    void tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip);

private:
    bool invoke(uint64_t hash, vise_native_ctx_v1& ctx) const;
    uint64_t resolve(const char* name);

    const vise_host_api_v1* host_ = nullptr;
    bool resolved_ = false;
    uint64_t fn_turn_face_ = 0;
    uint64_t fn_follow_offset_ = 0;
    uint64_t fn_combat_ped_ = 0;
    uint64_t fn_clear_tasks_ = 0;
    uint64_t fn_play_facial_ = 0;

    std::mutex mu_;
    std::queue<QueuedAction> queue_;
    bool lip_active_ = false;
    uint32_t lip_npc_id_ = 0;
};

} // namespace leonida::world
