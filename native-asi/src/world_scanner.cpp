#include "world_scanner.h"
#include "../include/json_min.h"
#include <cmath>
#include <cstdio>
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

inline void unpack_v3(const uint64_t* slots, audio::Vec3& out) {
    std::memcpy(&out.x, slots, 4);
    std::memcpy(&out.y, reinterpret_cast<const uint8_t*>(slots) + 4, 4);
    std::memcpy(&out.z, slots + 1, 4);
}
} // namespace

std::string EntityHandle16::signature() const {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "ped_%08llx_%08llx",
        static_cast<unsigned long long>(lo & 0xFFFFFFFFull),
        static_cast<unsigned long long>(hi & 0xFFFFFFFFull));
    return buf;
}

void WorldScanner::init(const vise_host_api_v1* host) {
    host_ = host;
    resolved_ = false;
}

uint64_t WorldScanner::resolve(const char* name) {
    if (!host_ || !host_->resolve_native_name) return 0;
    uint64_t h = 0;
    if (host_->resolve_native_name(host_->ctx, sv(name), &h) == VISE_OK) {
        return h;
    }
    return 0;
}

bool WorldScanner::invoke(uint64_t hash, vise_native_ctx_v1& ctx) const {
    if (!host_ || !host_->invoke_native || hash == 0) return false;
    ctx.size = sizeof(vise_native_ctx_v1);
    return host_->invoke_native(host_->ctx, hash, &ctx) == VISE_OK;
}

bool WorldScanner::get_entity_coords(const EntityHandle16& ent, audio::Vec3& out) const {
    if (!ent.valid() || !fn_entity_coords_) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 3;
    ctx.args[0] = ent.lo;
    ctx.args[1] = ent.hi;
    ctx.args[2] = 1;
    if (!invoke(fn_entity_coords_, ctx) || ctx.return_count < 2) return false;
    unpack_v3(ctx.returns, out);
    return true;
}

bool WorldScanner::get_ped_head_coords(const EntityHandle16& ped, audio::Vec3& out) const {
    if (!ped.valid()) return false;
    if (fn_ped_bone_coords_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 6;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        ctx.args[2] = 31086; // SKEL_Head
        ctx.args[3] = pack_f32(0.0f);
        ctx.args[4] = pack_f32(0.0f);
        ctx.args[5] = pack_f32(0.0f);
        if (invoke(fn_ped_bone_coords_, ctx) && ctx.return_count >= 2) {
            unpack_v3(ctx.returns, out);
            return true;
        }
    }
    return get_entity_coords(ped, out);
}

EntityHandle16 WorldScanner::find_by_short_id(uint32_t short_id) const {
    for (const auto& n : last_nearby_) {
        if (n.handle.short_id() == short_id) return n.handle;
    }
    return {};
}

WorldSample WorldScanner::sample() {
    WorldSample s;
    if (!host_) return s;

    if (!resolved_) {
        fn_player_ped_id_   = resolve("PLAYER::PLAYER_PED_ID");
        fn_player_id_       = resolve("PLAYER::PLAYER_ID");
        fn_wanted_level_    = resolve("PLAYER::GET_PLAYER_WANTED_LEVEL");
        fn_aimed_entity_    = resolve("PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT");
        fn_cam_coord_       = resolve("CAMERA::GET_GAMEPLAY_CAM_COORD");
        fn_cam_rot_         = resolve("CAMERA::GET_GAMEPLAY_CAM_ROT");
        fn_entity_coords_   = resolve("ENTITY::GET_ENTITY_COORDS");
        fn_entity_model_    = resolve("ENTITY::GET_ENTITY_MODEL");
        fn_closest_ped_     = resolve("PED::GET_CLOSEST_PED");
        fn_ped_bone_coords_ = resolve("PED::GET_PED_BONE_COORDS");
        fn_is_ped_male_     = resolve("PED::IS_PED_MALE");
        fn_is_ped_dead_     = resolve("PED::IS_PED_DEAD_OR_DYING");
        fn_is_ped_in_veh_   = resolve("PED::IS_PED_IN_ANY_VEHICLE");
        fn_is_ped_shooting_ = resolve("PED::IS_PED_SHOOTING");
        fn_clock_hours_     = resolve("CLOCK::GET_CLOCK_HOURS");
        fn_clock_minutes_   = resolve("CLOCK::GET_CLOCK_MINUTES");
        resolved_ = (fn_player_ped_id_ != 0);
    }

    // Player Ped
    if (fn_player_ped_id_) {
        vise_native_ctx_v1 ctx{};
        if (invoke(fn_player_ped_id_, ctx) && ctx.return_count >= 2) {
            s.player_ped.lo = ctx.returns[0];
            s.player_ped.hi = ctx.returns[1];
        }
    }
    if (!s.player_ped.valid()) return s;

    get_entity_coords(s.player_ped, s.player_pos);

    // Camera coords & heading
    if (fn_cam_coord_) {
        vise_native_ctx_v1 ctx{};
        if (invoke(fn_cam_coord_, ctx) && ctx.return_count >= 2) {
            unpack_v3(ctx.returns, s.cam_pos);
        }
    } else {
        s.cam_pos = s.player_pos;
    }
    if (fn_cam_rot_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 1;
        ctx.args[0] = 2;
        if (invoke(fn_cam_rot_, ctx) && ctx.return_count >= 2) {
            audio::Vec3 rot{};
            unpack_v3(ctx.returns, rot);
            s.cam_heading_deg = rot.z;
        }
    }

    // Player shooting & wanted
    if (fn_is_ped_shooting_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = s.player_ped.lo;
        ctx.args[1] = s.player_ped.hi;
        if (invoke(fn_is_ped_shooting_, ctx) && ctx.return_count >= 1) {
            s.player_shooting = (ctx.returns[0] != 0);
        }
    }
    if (fn_player_id_ && fn_wanted_level_) {
        vise_native_ctx_v1 pid{};
        if (invoke(fn_player_id_, pid) && pid.return_count >= 1) {
            vise_native_ctx_v1 wl{};
            wl.arg_count = 1;
            wl.args[0] = pid.returns[0];
            if (invoke(fn_wanted_level_, wl) && wl.return_count >= 1) {
                s.wanted_level = static_cast<int>(wl.returns[0]);
            }
        }
    }

    // Clock
    if (fn_clock_hours_ && fn_clock_minutes_) {
        vise_native_ctx_v1 ch{}, cm{};
        int hh = 12, mm = 0;
        if (invoke(fn_clock_hours_, ch) && ch.return_count >= 1) hh = static_cast<int>(ch.returns[0]);
        if (invoke(fn_clock_minutes_, cm) && cm.return_count >= 1) mm = static_cast<int>(cm.returns[0]);
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hh % 24, mm % 60);
        s.game_time = tbuf;
    }

    // Aimed entity
    EntityHandle16 aimed{};
    if (fn_player_id_ && fn_aimed_entity_) {
        vise_native_ctx_v1 pid{};
        if (invoke(fn_player_id_, pid) && pid.return_count >= 1) {
            uint64_t out_ent[2]{};
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 2;
            ctx.args[0] = pid.returns[0];
            ctx.args[1] = reinterpret_cast<uint64_t>(out_ent);
            if (invoke(fn_aimed_entity_, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0) {
                aimed.lo = out_ent[0];
                aimed.hi = out_ent[1];
            }
        }
    }

    auto inspect_ped = [&](const EntityHandle16& h, bool is_aim) {
        if (!h.valid() || (h.lo == s.player_ped.lo && h.hi == s.player_ped.hi)) return;
        for (const auto& existing : s.nearby) {
            if (existing.handle.lo == h.lo && existing.handle.hi == h.hi) return;
        }
        if (fn_is_ped_dead_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 3;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            ctx.args[2] = 1;
            if (invoke(fn_is_ped_dead_, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0) return;
        }
        ScannedNPC npc;
        npc.handle = h;
        npc.is_aimed = is_aim;
        if (get_entity_coords(h, npc.pos)) {
            float dx = npc.pos.x - s.player_pos.x;
            float dy = npc.pos.y - s.player_pos.y;
            float dz = npc.pos.z - s.player_pos.z;
            npc.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        if (fn_is_ped_male_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 2;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            if (invoke(fn_is_ped_male_, ctx) && ctx.return_count >= 1) {
                npc.gender = (ctx.returns[0] != 0) ? "male" : "female";
            }
        }
        if (fn_is_ped_in_veh_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 3;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            ctx.args[2] = 0;
            if (invoke(fn_is_ped_in_veh_, ctx) && ctx.return_count >= 1) {
                npc.in_vehicle = (ctx.returns[0] != 0);
            }
        }
        if (fn_entity_model_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 2;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            if (invoke(fn_entity_model_, ctx) && ctx.return_count >= 1) {
                npc.model_hash = static_cast<uint32_t>(ctx.returns[0]);
            }
        }
        s.nearby.push_back(npc);
        if (is_aim || s.target_index < 0) {
            s.target_index = static_cast<int>(s.nearby.size()) - 1;
        }
    };

    if (aimed.valid()) {
        inspect_ped(aimed, true);
    }

    // Closest pedestrian via PED::GET_CLOSEST_PED
    if (fn_closest_ped_) {
        uint64_t out_ped[2]{};
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 11;
        ctx.args[0] = pack_f32(s.player_pos.x);
        ctx.args[1] = pack_f32(s.player_pos.y);
        ctx.args[2] = pack_f32(s.player_pos.z);
        ctx.args[3] = pack_f32(25.0f);
        ctx.args[4] = 1;
        ctx.args[5] = 1;
        ctx.args[6] = reinterpret_cast<uint64_t>(out_ped);
        ctx.args[7] = 0;
        ctx.args[8] = 0;
        ctx.args[9] = 0;
        ctx.args[10] = static_cast<uint64_t>(-1);
        if (invoke(fn_closest_ped_, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0) {
            EntityHandle16 closest{out_ped[0], out_ped[1]};
            inspect_ped(closest, false);
        }
    }

    last_nearby_ = s.nearby;
    return s;
}

std::string WorldScanner::build_snapshot_json(const WorldSample& s) const {
    auto npc_json = [](const ScannedNPC& n) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            R"({"handle":%u,"signature":"%s","gender":"%s","age_bracket":"adult","distance":%.2f,"x":%.2f,"y":%.2f,"z":%.2f,"in_vehicle":%s,"is_aimed":%s})",
            n.handle.short_id(),
            n.handle.signature().c_str(),
            n.gender.c_str(),
            n.distance,
            n.pos.x, n.pos.y, n.pos.z,
            n.in_vehicle ? "true" : "false",
            n.is_aimed ? "true" : "false");
        return std::string(buf);
    };

    std::string out = "{";
    out += "\"zone\":\"" + json::escape(s.zone) + "\",";
    out += "\"weather\":\"" + json::escape(s.weather) + "\",";
    out += "\"game_time\":\"" + json::escape(s.game_time) + "\",";
    out += "\"wanted_level\":" + std::to_string(s.wanted_level) + ",";
    char pbuf[128];
    std::snprintf(pbuf, sizeof(pbuf), "\"player_x\":%.2f,\"player_y\":%.2f,\"player_z\":%.2f,",
        s.player_pos.x, s.player_pos.y, s.player_pos.z);
    out += pbuf;
    if (s.target_index >= 0 && s.target_index < static_cast<int>(s.nearby.size())) {
        out += "\"target_npc\":" + npc_json(s.nearby[s.target_index]) + ",";
    }
    out += "\"nearby_npcs\":[";
    for (size_t i = 0; i < s.nearby.size(); ++i) {
        if (i > 0) out += ",";
        out += npc_json(s.nearby[i]);
    }
    out += "]}";
    return out;
}

} // namespace leonida::world
