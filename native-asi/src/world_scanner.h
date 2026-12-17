#pragma once
#include "../third_party/vise/vise.h"
#include "spatial_audio.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace leonida::world {

struct EntityHandle16 {
    uint64_t lo = 0;
    uint64_t hi = 0;
    bool valid() const { return lo != 0 || hi != 0; }
    bool operator==(const EntityHandle16& o) const { return lo == o.lo && hi == o.hi; }
    bool operator!=(const EntityHandle16& o) const { return !(*this == o); }
    uint32_t short_id() const { return static_cast<uint32_t>((lo ^ (hi >> 17)) & 0xFFFFFFFFu); }
};

struct PedModelLookup {
    bool found = false;
    std::string gender = "male";      // "male" | "female"
    std::string age_bracket = "adult";// "young" | "adult" | "senior"
    std::string role = "local";
    std::string role_ptbr = "Morador";
    bool named_story = false;
};

struct ScannedNPC {
    EntityHandle16 handle;
    uint64_t model_hash = 0;
    std::string signature;
    std::string display_name;
    std::string gender = "male";
    std::string age_bracket = "adult";
    std::string role_ptbr = "Morador";
    bool named_story = false;
    audio::Vec3 pos;
    float distance = 0.0f;
    float cone_dot = -1.0f;
    float target_score = 1e9f;
    bool in_vehicle = false;
    bool is_aimed = false;
};

struct WorldSample {
    EntityHandle16 player_ped;
    audio::Vec3 player_pos;
    audio::Vec3 cam_pos;
    float cam_fwd_x = 0.0f;
    float cam_fwd_y = 1.0f;
    int wanted_level = 0;
    std::string game_time = "12:00";
    std::string weather = "Ensolarado";
    std::string zone = "Vice Beach";
    bool player_shooting = false;
    bool player_melee = false;
    std::vector<ScannedNPC> nearby;
    int target_index = -1;
};

// Pure helpers (unit-tested independently without game host)
uint32_t joaat32(const char* s);
PedModelLookup lookup_ped_model(uint64_t model_hash);
std::string weather_from_joaat32(uint32_t hash, float rain_level = -1.0f);
std::string resolve_leonida_zone(float x, float y);
std::string build_stable_npc_signature(uint64_t model_hash, const std::string& gender, const EntityHandle16& handle);
std::string deterministic_npc_name(const std::string& signature, const std::string& gender);
int select_and_rank_targets(std::vector<ScannedNPC>& nearby, uint32_t sticky_short_id = 0);

class WorldScanner {
public:
    void init(const vise_host_api_v1* host);
    WorldSample sample(uint32_t sticky_target_short_id = 0);

    void register_known_name(const std::string& signature, const std::string& name);
    std::string resolve_name(const std::string& signature, const std::string& gender) const;

    bool does_entity_exist(const EntityHandle16& ent) const;
    bool is_protected_ped(const EntityHandle16& ped) const;
    bool is_ped_male_cached(uint32_t short_id, const EntityHandle16& ped) const;
    bool get_entity_coords(const EntityHandle16& ent, audio::Vec3& out) const;
    bool get_ped_head_coords(const EntityHandle16& ped, audio::Vec3& out) const;
    EntityHandle16 find_by_short_id(uint32_t short_id) const;
    EntityHandle16 find_by_signature(const std::string& sig) const;
    EntityHandle16 find_player_or_nearby_vehicle(const WorldSample& world) const;
    int get_vehicle_max_passengers(const EntityHandle16& veh) const;
    std::string build_snapshot_json(const WorldSample& s) const;

    // Shared circuit-breaker native invoker (disables any faulting native hash for rest of session)
    bool safe_invoke(uint64_t hash, vise_native_ctx_v1& ctx, const char* debug_name = nullptr) const;

private:
    uint64_t resolve(const char* name);

    const vise_host_api_v1* host_ = nullptr;
    bool resolved_ = false;

    uint64_t fn_player_ped_id_ = 0;
    uint64_t fn_player_index_ = 0;
    uint64_t fn_wanted_level_ = 0;
    uint64_t fn_aimed_entity_ = 0;
    uint64_t fn_is_aiming_at_ = 0;
    uint64_t fn_cam_coord_ = 0;
    uint64_t fn_does_exist_ = 0;
    uint64_t fn_entity_coords_ = 0;
    uint64_t fn_entity_fwd_ = 0;
    uint64_t fn_entity_model_ = 0;
    uint64_t fn_is_entity_ped_ = 0;
    uint64_t fn_is_entity_veh_ = 0;
    uint64_t fn_is_entity_visible_ = 0;
    uint64_t fn_is_mission_entity_ = 0;
    uint64_t fn_create_itemset_ = 0;
    uint64_t fn_destroy_itemset_ = 0;
    uint64_t fn_get_itemset_size_ = 0;
    uint64_t fn_get_indexed_item_ = 0;
    uint64_t fn_entities_near_pt_ = 0;
    uint64_t fn_ped_from_item_ = 0;
    uint64_t fn_veh_from_item_ = 0;
    uint64_t fn_closest_ped_ = 0;
    uint64_t fn_is_ped_human_ = 0;
    uint64_t fn_is_ped_player_ = 0;
    uint64_t fn_is_ped_male_ = 0;
    uint64_t fn_is_ped_dead_ = 0;
    uint64_t fn_is_ped_in_veh_ = 0;
    uint64_t fn_is_ped_shooting_ = 0;
    uint64_t fn_is_ped_melee_ = 0;
    uint64_t fn_veh_ped_using_ = 0;
    uint64_t fn_veh_max_pass_ = 0;
    uint64_t fn_closest_veh_ = 0;
    uint64_t fn_clock_hours_ = 0;
    uint64_t fn_clock_minutes_ = 0;
    uint64_t fn_curr_weather_ = 0;
    uint64_t fn_prev_weather_ = 0;
    uint64_t fn_next_weather_ = 0;
    uint64_t fn_rain_level_ = 0;

    mutable std::mutex cache_mu_;
    mutable std::vector<ScannedNPC> last_nearby_;
    mutable std::unordered_map<std::string, std::string> known_names_;
    mutable std::vector<uint64_t> dead_natives_;
};

} // namespace leonida::world
