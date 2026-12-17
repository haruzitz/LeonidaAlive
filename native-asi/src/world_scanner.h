#pragma once
#include "../third_party/vise/vise.h"
#include "spatial_audio.h"
#include <cstdint>
#include <string>
#include <vector>

namespace leonida::world {

struct EntityHandle16 {
    uint64_t lo = 0;
    uint64_t hi = 0;
    bool valid() const { return lo != 0 || hi != 0; }
    uint32_t short_id() const { return static_cast<uint32_t>(lo & 0xFFFFFFFFu); }
    std::string signature() const;
};

struct ScannedNPC {
    EntityHandle16 handle;
    uint32_t model_hash = 0;
    std::string gender = "male";
    audio::Vec3 pos;
    float distance = 0.0f;
    bool in_vehicle = false;
    bool is_aimed = false;
};

struct WorldSample {
    EntityHandle16 player_ped;
    audio::Vec3 player_pos;
    audio::Vec3 cam_pos;
    float cam_heading_deg = 0.0f;
    int wanted_level = 0;
    std::string game_time = "12:00";
    std::string weather = "Ensolarado";
    std::string zone = "Vice Beach";
    bool player_shooting = false;
    std::vector<ScannedNPC> nearby;
    int target_index = -1;
};

class WorldScanner {
public:
    void init(const vise_host_api_v1* host);
    WorldSample sample();

    bool get_entity_coords(const EntityHandle16& ent, audio::Vec3& out) const;
    bool get_ped_head_coords(const EntityHandle16& ped, audio::Vec3& out) const;
    EntityHandle16 find_by_short_id(uint32_t short_id) const;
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
    uint64_t fn_closest_ped_ = 0;
    uint64_t fn_ped_bone_coords_ = 0;
    uint64_t fn_is_ped_male_ = 0;
    uint64_t fn_is_ped_dead_ = 0;
    uint64_t fn_is_ped_in_veh_ = 0;
    uint64_t fn_is_ped_shooting_ = 0;
    uint64_t fn_clock_hours_ = 0;
    uint64_t fn_clock_minutes_ = 0;

    mutable std::vector<ScannedNPC> last_nearby_;
};

} // namespace leonida::world
