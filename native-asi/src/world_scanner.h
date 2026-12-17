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
    uint32_t short_id() const { return static_cast<uint32_t>((lo ^ (hi >> 17)) & 0xFFFFFFFFu); }
};

struct ScannedNPC {
    EntityHandle16 handle;
    uint64_t model_hash = 0;
    std::string signature;
    std::string display_name;
    std::string gender = "male";
    audio::Vec3 pos;
    float distance = 0.0f;
    float cone_dot = -1.0f;
    bool in_vehicle = false;
    bool is_aimed = false;
};

struct WorldSample {
    EntityHandle16 player_ped;
    audio::Vec3 player_pos;
    audio::Vec3 cam_pos;
    float cam_heading_deg = 0.0f;
    float cam_fwd_x = 0.0f;
    float cam_fwd_y = 1.0f;
    int wanted_level = 0;
    std::string game_time = "12:00";
    std::string weather = "Ensolarado";
    std::string zone = "Vice Beach";
    bool player_shooting = false;
    std::vector<ScannedNPC> nearby;
    int target_index = -1;
};

// Pure helpers (unit-tested independently)
uint32_t joaat32(const char* s);
std::string weather_from_joaat32(uint32_t hash);
std::string resolve_leonida_zone(float x, float y);
std::string build_stable_npc_signature(uint64_t model_hash, const std::string& gender, const EntityHandle16& handle);
std::string deterministic_npc_name(const std::string& signature, const std::string& gender);

class WorldScanner {
public:
    void init(const vise_host_api_v1* host);
    WorldSample sample();

    void register_known_name(const std::string& signature, const std::string& name);
    std::string resolve_name(const std::string& signature, const std::string& gender) const;

    bool get_entity_coords(const EntityHandle16& ent, audio::Vec3& out) const;
    bool get_ped_head_coords(const EntityHandle16& ped, audio::Vec3& out) const;
    EntityHandle16 find_by_short_id(uint32_t short_id) const;
    EntityHandle16 find_by_signature(const std::string& sig) const;
    EntityHandle16 find_player_or_nearby_vehicle(const WorldSample& world) const;
    std::string build_snapshot_json(const WorldSample& s) const;

private:
    uint64_t resolve(const char* name);
    bool invoke(uint64_t hash, vise_native_ctx_v1& ctx) const;

    const vise_host_api_v1* host_ = nullptr;
    bool resolved_ = false;

    uint64_t fn_player_ped_id_ = 0;
    uint64_t fn_player_id_ = 0;
    uint64_t fn_wanted_level_ = 0;
    uint64_t fn_aimed_entity_ = 0;
    uint64_t fn_cam_coord_ = 0;
    uint64_t fn_cam_rot_ = 0;
    uint64_t fn_entity_coords_ = 0;
    uint64_t fn_entity_model_ = 0;
    uint64_t fn_is_entity_ped_ = 0;
    uint64_t fn_is_entity_visible_ = 0;
    uint64_t fn_create_itemset_ = 0;
    uint64_t fn_destroy_itemset_ = 0;
    uint64_t fn_get_itemset_size_ = 0;
    uint64_t fn_get_indexed_item_ = 0;
    uint64_t fn_entities_near_pt_ = 0;
    uint64_t fn_ped_from_item_ = 0;
    uint64_t fn_veh_from_item_ = 0;
    uint64_t fn_closest_ped_ = 0;
    uint64_t fn_ped_bone_coords_ = 0;
    uint64_t fn_is_ped_human_ = 0;
    uint64_t fn_is_ped_player_ = 0;
    uint64_t fn_is_ped_male_ = 0;
    uint64_t fn_is_ped_dead_ = 0;
    uint64_t fn_is_ped_in_veh_ = 0;
    uint64_t fn_is_ped_shooting_ = 0;
    uint64_t fn_veh_ped_using_ = 0;
    uint64_t fn_closest_veh_ = 0;
    uint64_t fn_clock_hours_ = 0;
    uint64_t fn_clock_minutes_ = 0;
    uint64_t fn_prev_weather_ = 0;
    uint64_t fn_next_weather_ = 0;

    mutable std::mutex cache_mu_;
    mutable std::vector<ScannedNPC> last_nearby_;
    mutable std::unordered_map<std::string, std::string> known_names_;
};

} // namespace leonida::world
