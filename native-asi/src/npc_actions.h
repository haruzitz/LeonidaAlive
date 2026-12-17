#pragma once
#include "../third_party/vise/vise.h"
#include "lipsync.h"
#include "world_scanner.h"
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>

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
    CallPolice,
    Dance,
    TakePhoto,
    HandsUp,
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
// Uses 100% verified 1.0.2.1 ViceHook/LeonidaVoices native signatures + DOES_ENTITY_EXIST guards + rate limits.
class NpcActionExecutor {
public:
    void init(const vise_host_api_v1* host);
    void enqueue(uint32_t npc_short_id, const std::string& npc_sig, const std::string& action_str, const std::string& mood, uint32_t target_short_id = 0);
    void engage_conversation(const WorldScanner& scanner, const WorldSample& world, const std::vector<uint32_t>& participant_short_ids);
    void release_conversation(const WorldScanner& scanner, const WorldSample& world, uint32_t short_id = 0);
    void tick(const WorldScanner& scanner, const WorldSample& world, const audio::LipSyncState& lip);

private:
    uint64_t resolve(const char* name);
    void face_entity_safe(const WorldScanner& scanner, const EntityHandle16& ped, const EntityHandle16& target, int duration_ms);
    void look_at_entity_safe(const WorldScanner& scanner, const EntityHandle16& ped, const EntityHandle16& target, int duration_ms);
    void play_scripted_clip(const WorldScanner& scanner, const EntityHandle16& ped, uint32_t dict, uint32_t clip, int duration_ms);
    void request_and_play_gesture(const WorldScanner& scanner, uint32_t short_id, const EntityHandle16& ped, uint32_t dict, uint32_t clip, int duration_ms);

    const vise_host_api_v1* host_ = nullptr;
    bool resolved_ = false;
    uint64_t fn_turn_face_ = 0;
    uint64_t fn_follow_offset_ = 0;
    uint64_t fn_keep_task_ = 0;
    uint64_t fn_enter_vehicle_ = 0;
    uint64_t fn_is_seat_free_ = 0;
    uint64_t fn_flee_ped_ = 0;
    uint64_t fn_combat_ped_ = 0;
    uint64_t fn_clear_tasks_ = 0;
    uint64_t fn_block_events_ = 0;
    uint64_t fn_can_gesture_ = 0;
    uint64_t fn_head_ik_ = 0;
    uint64_t fn_auto_lookat_ = 0;
    uint64_t fn_play_facial_ = 0;
    uint64_t fn_clear_facial_ = 0;
    uint64_t fn_does_dict_exist_ = 0;
    uint64_t fn_req_dict_ = 0;
    uint64_t fn_has_dict_ = 0;
    uint64_t fn_play_scripted_anim_ = 0;
    uint64_t fn_is_ambient_playing_ = 0;
    uint64_t fn_stop_ambient_speech_ = 0;
    uint64_t fn_stop_ped_speaking_ = 0;
    uint64_t fn_stand_still_ = 0x126CE6A66E641EC1ull;
    uint64_t fn_look_at_entity_ = 0x794E332BFAC1C285ull;
    uint64_t fn_clear_look_at_ = 0x4E646976F07FB0E2ull;
    uint64_t fn_wander_standard_ = 0xD8B095E444631F88ull;
    uint64_t fn_start_scenario_ = 0xEDD6EAB0ADB4ABC9ull;
    uint64_t fn_hands_up_ = 0x865806EF0D154CE6ull;
    uint64_t fn_no_longer_needed_ = 0xC9AB631CDA6A22BDull;
    uint64_t fn_raise_wanted_ = 0x88C97E5E37D82C5Full;
    uint64_t fn_combat_ability_ = 0xC94D0257389DD3F2ull;
    uint64_t fn_combat_attrs_ = 0xF86A1FE660886B8Cull;

    struct EngagedPed {
        uint32_t short_id = 0;
        EntityHandle16 handle{};
        uint64_t last_refresh_ms = 0;
    };

    struct PendingAnim {
        uint32_t short_id = 0;
        uint32_t dict = 0;
        uint32_t clip = 0;
        int duration_ms = 2500;
        uint64_t requested_at_ms = 0;
    };

    std::mutex mu_;
    std::queue<QueuedAction> queue_;
    std::vector<EngagedPed> engaged_peds_;
    PendingAnim pending_anim_{};
    std::unordered_map<uint32_t, uint64_t> last_task_ms_;

    bool lip_session_active_ = false;
    bool lip_alternate_ = false;
    uint32_t lip_npc_id_ = 0;
    uint64_t next_facial_ms_ = 0;
    uint64_t last_dict_req_ms_ = 0;
    uint64_t next_talk_gesture_ms_ = 0;
    std::string active_mood_ = "neutro";
};

} // namespace leonida::world
