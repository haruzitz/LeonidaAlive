#include "world_scanner.h"
#include "../include/json_min.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace leonida::world {

namespace {
constexpr float kPi = 3.14159265358979323846f;

inline vise_str_view_t sv(const char* s) {
    return vise_str_view_t{s, s ? std::strlen(s) : 0};
}

inline uint64_t pack_f32(float v) {
    uint64_t slot = 0;
    std::memcpy(&slot, &v, sizeof(float));
    return slot;
}

// Verified VISE ABI 1.1 v3 layout: 2 consecutive 64-bit slots: [x, y] in slot 0, [z, 0] in slot 1.
inline void pack_v3(uint64_t* dst2, float x, float y, float z) {
    uint8_t b0[8]{};
    uint8_t b1[8]{};
    std::memcpy(b0, &x, 4);
    std::memcpy(b0 + 4, &y, 4);
    std::memcpy(b1, &z, 4);
    std::memcpy(&dst2[0], b0, 8);
    std::memcpy(&dst2[1], b1, 8);
}

inline void unpack_v3(const uint64_t* slots, audio::Vec3& out) {
    std::memcpy(&out.x, slots, 4);
    std::memcpy(&out.y, reinterpret_cast<const uint8_t*>(slots) + 4, 4);
    std::memcpy(&out.z, slots + 1, 4);
}

bool is_protagonist_model(uint64_t h) {
    return h == 0x6B13B6B43F959856ull || // player_story000_00
           h == 0xFBF1DAE41545B75Dull || // player_story000_01
           h == 0xC2EF4E3028B7EF11ull || // player_zero
           h == 0x0D55AC9A19F4487Aull;   // player_one
}
} // namespace

uint32_t joaat32(const char* s) {
    uint32_t hash = 0;
    if (!s) return 0;
    while (*s) {
        unsigned char c = static_cast<unsigned char>(*s++);
        c = static_cast<unsigned char>(std::tolower(c));
        hash += c;
        hash += (hash << 10);
        hash ^= (hash >> 6);
    }
    hash += (hash << 3);
    hash ^= (hash >> 11);
    hash += (hash << 15);
    return hash;
}

std::string weather_from_joaat32(uint32_t h) {
    struct Entry { const char* key; const char* ptbr; };
    static constexpr Entry kWeathers[] = {
        {"sun",          "Ensolarado"},
        {"sunny",        "Ensolarado"},
        {"clear",        "Céu Limpo"},
        {"extrasunny",   "Sol Forte"},
        {"clouds",       "Parcialmente Nublado"},
        {"cloudy",       "Nublado"},
        {"overcast",     "Encoberto"},
        {"drizzle",      "Garoa"},
        {"rain",         "Chuva"},
        {"hail",         "Granizo"},
        {"thunder",      "Trovoadas"},
        {"thunderstorm", "Tempestade"},
        {"hurricane",    "Furacão Tropical"},
        {"wind",         "Ventania"},
        {"fog",          "Neblina"},
        {"foggy",        "Nevoeiro"},
        {"misty",        "Sereno"},
        {"smog",         "Mormaço"},
        {"snow",         "Frio Intenso"}
    };
    for (const auto& e : kWeathers) {
        if (joaat32(e.key) == h) return e.ptbr;
    }
    return "Ensolarado";
}

// Binary-verified GTA VI 1.0.2.1 Leonida district coordinate anchors (from scarlett-1.0.2.1-assets)
std::string resolve_leonida_zone(float x, float y) {
    struct District { const char* name; float x; float y; float radius_bias; };
    static constexpr District kDistricts[] = {
        {"Ocean Beach",            210.0f, -1520.0f, 1.0f},
        {"Vice Beach South",       123.0f, -1631.7f, 1.0f},
        {"Downtown Vice City",     -16.9f,  -905.0f, 1.0f},
        {"Wynwood",               -360.0f,  -220.0f, 1.0f},
        {"Little Cuba",           -780.0f,  -540.0f, 1.0f},
        {"Viceport",              -410.0f, -1950.0f, 1.0f},
        {"Vice City Central Coast",-1102.2f, 789.8f, 1.0f},
        {"Vice City Metro Leste", -488.0f,  1252.0f, 1.0f},
        {"Vice Keys",            -2275.6f, -5709.0f, 1.15f},
        {"Vice Keys Leste",       -998.3f, -5725.0f, 1.15f},
        {"South Coast Beach",    -3066.6f, -3686.3f, 1.15f},
        {"Grassrivers",          -4495.0f, -3739.0f, 1.25f},
        {"Port Gellhorn",        -6373.7f,  3844.0f, 1.35f},
        {"Mount Kalaga",         -1800.0f,  6800.0f, 1.40f}
    };
    const char* best = "Vice City";
    float best_score = 1e18f;
    for (const auto& d : kDistricts) {
        float dx = x - d.x;
        float dy = y - d.y;
        float dist = std::sqrt(dx * dx + dy * dy) / d.radius_bias;
        if (dist < best_score) {
            best_score = dist;
            best = d.name;
        }
    }
    return best;
}

std::string build_stable_npc_signature(uint64_t model_hash, const std::string& gender, const EntityHandle16& handle) {
    char g = (!gender.empty() && (gender[0] == 'f' || gender[0] == 'F')) ? 'f' : 'm';
    uint32_t m32 = static_cast<uint32_t>((model_hash ^ (model_hash >> 32)) & 0xFFFFFFFFu);
    uint32_t slot = static_cast<uint32_t>(handle.lo & 0xFFFFu);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "ped_%c_%08x_%04x", g, m32, slot);
    return buf;
}

std::string deterministic_npc_name(const std::string& signature, const std::string& gender) {
    static const char* kMaleFirst[] = {
        "Rafael", "Lucas", "Thiago", "Bruno", "Gabriel", "Diego", "Mateus", "Rodrigo",
        "Felipe", "André", "Caio", "Leonardo", "Gustavo", "Vitor", "Eduardo", "Henrique"
    };
    static const char* kFemaleFirst[] = {
        "Juliana", "Marina", "Larissa", "Fernanda", "Bianca", "Carla", "Camila", "Beatriz",
        "Letícia", "Amanda", "Natália", "Isabela", "Patrícia", "Priscila", "Vanessa", "Bruna"
    };
    static const char* kLast[] = {
        "Costa", "Mendes", "Nogueira", "Teixeira", "Souza", "Santana", "Alves", "Duarte",
        "Prado", "Lima", "Ribeiro", "Monteiro", "Rocha", "Ferreira", "Barros", "Cardoso"
    };
    uint32_t h = joaat32(signature.c_str());
    bool fem = (!gender.empty() && (gender[0] == 'f' || gender[0] == 'F'));
    const char* first = fem ? kFemaleFirst[h % 16] : kMaleFirst[h % 16];
    const char* last = kLast[(h >> 8) % 16];
    return std::string(first) + " " + last;
}

void WorldScanner::init(const vise_host_api_v1* host) {
    host_ = host;
    resolved_ = false;
}

void WorldScanner::register_known_name(const std::string& signature, const std::string& name) {
    if (signature.empty() || name.empty()) return;
    std::lock_guard<std::mutex> lk(cache_mu_);
    known_names_[signature] = name;
}

std::string WorldScanner::resolve_name(const std::string& signature, const std::string& gender) const {
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        auto it = known_names_.find(signature);
        if (it != known_names_.end() && !it->second.empty()) {
            return it->second;
        }
    }
    return deterministic_npc_name(signature, gender);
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
        ctx.arg_count = 5;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        ctx.args[2] = 31086; // SKEL_Head
        pack_v3(&ctx.args[3], 0.0f, 0.0f, 0.0f);
        if (invoke(fn_ped_bone_coords_, ctx) && ctx.return_count >= 2) {
            unpack_v3(ctx.returns, out);
            return true;
        }
    }
    return get_entity_coords(ped, out);
}

EntityHandle16 WorldScanner::find_by_short_id(uint32_t short_id) const {
    if (short_id == 0) return {};
    std::lock_guard<std::mutex> lk(cache_mu_);
    for (const auto& n : last_nearby_) {
        if (n.handle.short_id() == short_id) return n.handle;
    }
    return {};
}

EntityHandle16 WorldScanner::find_by_signature(const std::string& sig) const {
    if (sig.empty()) return {};
    std::lock_guard<std::mutex> lk(cache_mu_);
    for (const auto& n : last_nearby_) {
        if (n.signature == sig) return n.handle;
    }
    return {};
}

EntityHandle16 WorldScanner::find_player_or_nearby_vehicle(const WorldSample& world) const {
    if (!world.player_ped.valid()) return {};

    // 1. Player's active vehicle via verified 1.0.2.1 PED::GET_VEHICLE_PED_IS_USING (h,b->h)
    if (fn_veh_ped_using_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 3;
        ctx.args[0] = world.player_ped.lo;
        ctx.args[1] = world.player_ped.hi;
        ctx.args[2] = 0;
        if (invoke(fn_veh_ped_using_, ctx) && ctx.return_count >= 2) {
            EntityHandle16 veh{ctx.returns[0], ctx.returns[1]};
            if (veh.valid()) return veh;
        }
    }

    // 2. Itemset scan for vehicles within 18m (kind = 2)
    if (fn_create_itemset_ && fn_entities_near_pt_ && fn_get_itemset_size_ &&
        fn_get_indexed_item_ && fn_veh_from_item_ && fn_destroy_itemset_) {
        vise_native_ctx_v1 cset{};
        cset.arg_count = 1;
        cset.args[0] = 1;
        if (invoke(fn_create_itemset_, cset) && cset.return_count >= 1) {
            int32_t set_id = static_cast<int32_t>(cset.returns[0]);
            EntityHandle16 best{};
            float best_d2 = 1e9f;

            vise_native_ctx_v1 near_ctx{};
            near_ctx.arg_count = 5;
            pack_v3(&near_ctx.args[0], world.player_pos.x, world.player_pos.y, world.player_pos.z);
            near_ctx.args[2] = pack_f32(18.0f);
            near_ctx.args[3] = static_cast<uint64_t>(set_id);
            near_ctx.args[4] = 2; // vehicles
            if (invoke(fn_entities_near_pt_, near_ctx)) {
                vise_native_ctx_v1 sz{};
                sz.arg_count = 1;
                sz.args[0] = static_cast<uint64_t>(set_id);
                if (invoke(fn_get_itemset_size_, sz) && sz.return_count >= 1) {
                    int count = std::min(static_cast<int>(sz.returns[0]), 24);
                    for (int i = 0; i < count; ++i) {
                        vise_native_ctx_v1 gi{};
                        gi.arg_count = 2;
                        gi.args[0] = static_cast<uint64_t>(i);
                        gi.args[1] = static_cast<uint64_t>(set_id);
                        if (!invoke(fn_get_indexed_item_, gi) || gi.return_count < 1) continue;

                        vise_native_ctx_v1 gv{};
                        gv.arg_count = 1;
                        gv.args[0] = gi.returns[0];
                        if (!invoke(fn_veh_from_item_, gv) || gv.return_count < 2) continue;
                        EntityHandle16 v{gv.returns[0], gv.returns[1]};
                        audio::Vec3 vp{};
                        if (v.valid() && get_entity_coords(v, vp)) {
                            float dx = vp.x - world.player_pos.x;
                            float dy = vp.y - world.player_pos.y;
                            float d2 = dx * dx + dy * dy;
                            if (d2 < best_d2) {
                                best_d2 = d2;
                                best = v;
                            }
                        }
                    }
                }
            }
            vise_native_ctx_v1 dset{};
            dset.arg_count = 1;
            dset.args[0] = static_cast<uint64_t>(set_id);
            invoke(fn_destroy_itemset_, dset);
            if (best.valid()) return best;
        }
    }

    // 3. Fallback VEHICLE::GET_CLOSEST_VEHICLE (v3,f32,u64,i32->h)
    if (fn_closest_veh_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 5;
        pack_v3(&ctx.args[0], world.player_pos.x, world.player_pos.y, world.player_pos.z);
        ctx.args[2] = pack_f32(18.0f);
        ctx.args[3] = 0;
        ctx.args[4] = 70;
        if (invoke(fn_closest_veh_, ctx) && ctx.return_count >= 2) {
            return EntityHandle16{ctx.returns[0], ctx.returns[1]};
        }
    }
    return {};
}

WorldSample WorldScanner::sample() {
    WorldSample s;
    if (!host_) return s;

    if (!resolved_) {
        fn_player_ped_id_    = resolve("PLAYER::PLAYER_PED_ID");
        fn_player_id_        = resolve("PLAYER::PLAYER_ID");
        fn_wanted_level_     = resolve("PLAYER::GET_PLAYER_WANTED_LEVEL");
        fn_aimed_entity_     = resolve("PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT");
        fn_cam_coord_        = resolve("CAMERA::GET_GAMEPLAY_CAM_COORD");
        fn_cam_rot_          = resolve("CAMERA::GET_GAMEPLAY_CAM_ROT");
        fn_entity_coords_    = resolve("ENTITY::GET_ENTITY_COORDS");
        fn_entity_model_     = resolve("ENTITY::GET_ENTITY_MODEL");
        fn_is_entity_ped_    = resolve("ENTITY::IS_ENTITY_A_PED");
        fn_is_entity_visible_= resolve("ENTITY::IS_ENTITY_VISIBLE");
        fn_create_itemset_   = resolve("ITEMSETS::CREATE_ITEMSET");
        fn_destroy_itemset_  = resolve("ITEMSETS::DESTROY_ITEMSET");
        fn_get_itemset_size_ = resolve("ITEMSETS::GET_ITEMSET_SIZE");
        fn_get_indexed_item_ = resolve("ITEMSETS::GET_INDEXED_ITEM_IN_ITEMSET");
        fn_entities_near_pt_ = resolve("ENTITY::_GET_ENTITIES_NEAR_POINT");
        fn_ped_from_item_    = resolve("MISC::_GET_PED_FROM_INDEXED_ITEM");
        fn_veh_from_item_    = resolve("MISC::_GET_VEHICLE_FROM_INDEXED_ITEM");
        fn_closest_ped_      = resolve("PED::GET_CLOSEST_PED");
        fn_ped_bone_coords_  = resolve("PED::GET_PED_BONE_COORDS");
        fn_is_ped_human_     = resolve("PED::IS_PED_HUMAN");
        fn_is_ped_player_    = resolve("PED::IS_PED_A_PLAYER");
        fn_is_ped_male_      = resolve("PED::IS_PED_MALE");
        fn_is_ped_dead_      = resolve("PED::IS_PED_DEAD_OR_DYING");
        fn_is_ped_in_veh_    = resolve("PED::IS_PED_IN_ANY_VEHICLE");
        fn_is_ped_shooting_  = resolve("PED::IS_PED_SHOOTING");
        fn_veh_ped_using_    = resolve("PED::GET_VEHICLE_PED_IS_USING");
        fn_closest_veh_      = resolve("VEHICLE::GET_CLOSEST_VEHICLE");
        fn_clock_hours_      = resolve("CLOCK::GET_CLOCK_HOURS");
        fn_clock_minutes_    = resolve("CLOCK::GET_CLOCK_MINUTES");
        fn_prev_weather_     = resolve("MISC::GET_PREV_WEATHER_TYPE_HASH_NAME");
        fn_next_weather_     = resolve("MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME");
        resolved_ = (fn_player_ped_id_ != 0);
    }

    if (fn_player_ped_id_) {
        vise_native_ctx_v1 ctx{};
        if (invoke(fn_player_ped_id_, ctx) && ctx.return_count >= 2) {
            s.player_ped.lo = ctx.returns[0];
            s.player_ped.hi = ctx.returns[1];
        }
    }
    if (!s.player_ped.valid()) return s;

    get_entity_coords(s.player_ped, s.player_pos);
    s.zone = resolve_leonida_zone(s.player_pos.x, s.player_pos.y);

    // Real GTA VI 1.0.2.1 weather hash lookup
    if (fn_prev_weather_) {
        vise_native_ctx_v1 wx{};
        if (invoke(fn_prev_weather_, wx) && wx.return_count >= 1 && wx.returns[0] != 0) {
            s.weather = weather_from_joaat32(static_cast<uint32_t>(wx.returns[0]));
        } else if (fn_next_weather_ && invoke(fn_next_weather_, wx) && wx.return_count >= 1 && wx.returns[0] != 0) {
            s.weather = weather_from_joaat32(static_cast<uint32_t>(wx.returns[0]));
        }
    }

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
        ctx.args[0] = 2; // ROT_ORDER_ZYX
        if (invoke(fn_cam_rot_, ctx) && ctx.return_count >= 2) {
            audio::Vec3 rot{};
            unpack_v3(ctx.returns, rot);
            s.cam_heading_deg = rot.z;
            float rad = rot.z * (kPi / 180.0f);
            s.cam_fwd_x = -std::sin(rad);
            s.cam_fwd_y = std::cos(rad);
        }
    }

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

    if (fn_clock_hours_ && fn_clock_minutes_) {
        vise_native_ctx_v1 ch{}, cm{};
        int hh = 12, mm = 0;
        if (invoke(fn_clock_hours_, ch) && ch.return_count >= 1) hh = static_cast<int>(ch.returns[0]);
        if (invoke(fn_clock_minutes_, cm) && cm.return_count >= 1) mm = static_cast<int>(cm.returns[0]);
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hh % 24, mm % 60);
        s.game_time = tbuf;
    }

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

    auto flag_h = [&](uint64_t fn, const EntityHandle16& h) -> bool {
        if (!fn) return true;
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = h.lo;
        ctx.args[1] = h.hi;
        return invoke(fn, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0;
    };

    auto inspect_ped = [&](const EntityHandle16& h, bool is_aim) {
        if (!h.valid() || (h.lo == s.player_ped.lo && h.hi == s.player_ped.hi)) return;
        for (const auto& existing : s.nearby) {
            if (existing.handle.lo == h.lo && existing.handle.hi == h.hi) return;
        }
        if (fn_is_entity_ped_ && !flag_h(fn_is_entity_ped_, h)) return;
        if (fn_is_ped_human_ && !flag_h(fn_is_ped_human_, h)) return;
        if (fn_is_entity_visible_ && !flag_h(fn_is_entity_visible_, h)) return;
        if (fn_is_ped_player_ && flag_h(fn_is_ped_player_, h)) return;

        uint64_t model_h = 0;
        if (fn_entity_model_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 2;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            if (invoke(fn_entity_model_, ctx) && ctx.return_count >= 1) {
                model_h = ctx.returns[0];
            }
        }
        if (is_protagonist_model(model_h)) return;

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
        npc.model_hash = model_h;
        npc.is_aimed = is_aim;
        if (!get_entity_coords(h, npc.pos)) return;

        float dx = npc.pos.x - s.player_pos.x;
        float dy = npc.pos.y - s.player_pos.y;
        float dz = npc.pos.z - s.player_pos.z;
        npc.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!is_aim && npc.distance > 30.0f) return;

        float cdx = npc.pos.x - s.cam_pos.x;
        float cdy = npc.pos.y - s.cam_pos.y;
        float c2d = std::sqrt(cdx * cdx + cdy * cdy);
        if (c2d > 0.05f) {
            npc.cone_dot = (cdx / c2d) * s.cam_fwd_x + (cdy / c2d) * s.cam_fwd_y;
        } else {
            npc.cone_dot = 1.0f;
        }

        if (fn_is_ped_male_) {
            npc.gender = flag_h(fn_is_ped_male_, h) ? "male" : "female";
        }
        if (fn_is_ped_in_veh_) {
            // Verified 1.0.2.1 signature: h,b,b,b->b (5 slots)
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 5;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            ctx.args[2] = 0;
            ctx.args[3] = 0;
            ctx.args[4] = 0;
            if (invoke(fn_is_ped_in_veh_, ctx) && ctx.return_count >= 1) {
                npc.in_vehicle = (ctx.returns[0] != 0);
            }
        }

        npc.signature = build_stable_npc_signature(npc.model_hash, npc.gender, npc.handle);
        npc.display_name = resolve_name(npc.signature, npc.gender);
        s.nearby.push_back(std::move(npc));
    };

    if (aimed.valid()) {
        inspect_ped(aimed, true);
    }

    // Primary Multi-NPC discovery via live-verified GTA VI 1.0.2.1 ITEMSETS + ENTITY::_GET_ENTITIES_NEAR_POINT
    if (fn_create_itemset_ && fn_entities_near_pt_ && fn_get_itemset_size_ &&
        fn_get_indexed_item_ && fn_ped_from_item_ && fn_destroy_itemset_) {
        vise_native_ctx_v1 cset{};
        cset.arg_count = 1;
        cset.args[0] = 1;
        if (invoke(fn_create_itemset_, cset) && cset.return_count >= 1) {
            int32_t set_id = static_cast<int32_t>(cset.returns[0]);

            vise_native_ctx_v1 near_ctx{};
            near_ctx.arg_count = 5;
            pack_v3(&near_ctx.args[0], s.player_pos.x, s.player_pos.y, s.player_pos.z);
            near_ctx.args[2] = pack_f32(28.0f);
            near_ctx.args[3] = static_cast<uint64_t>(set_id);
            near_ctx.args[4] = 1; // PED_TYPE = 1
            if (invoke(fn_entities_near_pt_, near_ctx)) {
                vise_native_ctx_v1 sz{};
                sz.arg_count = 1;
                sz.args[0] = static_cast<uint64_t>(set_id);
                if (invoke(fn_get_itemset_size_, sz) && sz.return_count >= 1) {
                    int total = std::min(static_cast<int>(sz.returns[0]), 64);
                    for (int i = 0; i < total; ++i) {
                        vise_native_ctx_v1 gi{};
                        gi.arg_count = 2;
                        gi.args[0] = static_cast<uint64_t>(i);
                        gi.args[1] = static_cast<uint64_t>(set_id);
                        if (!invoke(fn_get_indexed_item_, gi) || gi.return_count < 1) continue;

                        vise_native_ctx_v1 gp{};
                        gp.arg_count = 1;
                        gp.args[0] = gi.returns[0];
                        if (!invoke(fn_ped_from_item_, gp) || gp.return_count < 2) continue;

                        inspect_ped(EntityHandle16{gp.returns[0], gp.returns[1]}, false);
                    }
                }
            }

            vise_native_ctx_v1 dset{};
            dset.arg_count = 1;
            dset.args[0] = static_cast<uint64_t>(set_id);
            invoke(fn_destroy_itemset_, dset);
        }
    }

    // Fallback multi-ring sampling via PED::GET_CLOSEST_PED (v3,f32,b,b,buf,b,b,b,b->b = 10 slots) if itemset returned none
    if (s.nearby.empty() && fn_closest_ped_) {
        static constexpr float kOffsets[9][2] = {
            {0.0f, 0.0f}, {5.0f, 0.0f}, {-5.0f, 0.0f}, {0.0f, 5.0f}, {0.0f, -5.0f},
            {11.0f, 11.0f}, {-11.0f, 11.0f}, {11.0f, -11.0f}, {-11.0f, -11.0f}
        };
        for (const auto& off : kOffsets) {
            uint64_t out_ped[2]{};
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 10;
            pack_v3(&ctx.args[0], s.player_pos.x + off[0], s.player_pos.y + off[1], s.player_pos.z);
            ctx.args[2] = pack_f32(10.0f);
            ctx.args[3] = 1;
            ctx.args[4] = 1;
            ctx.args[5] = reinterpret_cast<uint64_t>(out_ped);
            ctx.args[6] = 0;
            ctx.args[7] = 0;
            ctx.args[8] = 0;
            ctx.args[9] = 0;
            if (invoke(fn_closest_ped_, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0) {
                inspect_ped(EntityHandle16{out_ped[0], out_ped[1]}, false);
            }
        }
    }

    // Sort by distance and cap to top 12 nearby live human NPCs
    std::sort(s.nearby.begin(), s.nearby.end(), [](const ScannedNPC& a, const ScannedNPC& b) {
        if (a.is_aimed != b.is_aimed) return a.is_aimed > b.is_aimed;
        return a.distance < b.distance;
    });
    if (s.nearby.size() > 12) {
        s.nearby.resize(12);
    }

    // Select precise target_npc: aimed > camera forward cone (<=16m, dot >= 0.58) > closest (<=10m)
    float best_score = 1e9f;
    for (size_t i = 0; i < s.nearby.size(); ++i) {
        const auto& n = s.nearby[i];
        if (n.is_aimed) {
            s.target_index = static_cast<int>(i);
            break;
        }
        if (n.distance <= 16.0f && n.cone_dot >= 0.58f) {
            float score = n.distance / (0.35f + n.cone_dot);
            if (score < best_score) {
                best_score = score;
                s.target_index = static_cast<int>(i);
            }
        }
    }
    if (s.target_index < 0 && !s.nearby.empty() && s.nearby[0].distance <= 12.0f) {
        s.target_index = 0;
    }

    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        last_nearby_ = s.nearby;
    }
    return s;
}

std::string WorldScanner::build_snapshot_json(const WorldSample& s) const {
    auto npc_json = [](const ScannedNPC& n) {
        char buf[640];
        std::snprintf(buf, sizeof(buf),
            R"({"handle":%u,"signature":"%s","name":"%s","gender":"%s","age_bracket":"adult","distance":%.2f,"x":%.2f,"y":%.2f,"z":%.2f,"in_vehicle":%s,"is_aimed":%s})",
            n.handle.short_id(),
            n.signature.c_str(),
            json::escape(n.display_name).c_str(),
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
