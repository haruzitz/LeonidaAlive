#include "world_scanner.h"
#include "../include/json_min.h"
#include "scenarios_table.inc"
#include "weapons_table.inc"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace leonida::world {

namespace {

#include "peds_table.inc"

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

std::string translate_ped_role_ptbr(const char* role, bool female) {
    if (!role || !*role) return female ? "Moradora" : "Morador";
    std::string r(role);
    if (r.find("police") != std::string::npos || r.find("SWAT") != std::string::npos || r.find("sheriff") != std::string::npos) {
        return "Policial";
    }
    if (r.find("security") != std::string::npos || r.find("guard") != std::string::npos || r.find("bouncer") != std::string::npos) {
        return "Segurança";
    }
    if (r.find("biker") != std::string::npos) return "Motociclista";
    if (r.find("tourist") != std::string::npos) return "Turista";
    if (r.find("office") != std::string::npos || r.find("corporate") != std::string::npos) {
        return female ? "Executiva" : "Executivo";
    }
    if (r.find("beach") != std::string::npos || r.find("swim") != std::string::npos) {
        return "Banhista";
    }
    if (r.find("gym") != std::string::npos || r.find("sport") != std::string::npos || r.find("fitness") != std::string::npos) {
        return "Atleta";
    }
    if (r.find("hip-hop") != std::string::npos || r.find("club") != std::string::npos || r.find("party") != std::string::npos) {
        return female ? "Frequentadora da Noite" : "Frequentador da Noite";
    }
    if (r.find("service") != std::string::npos || r.find("staff") != std::string::npos) {
        return female ? "Atendente" : "Funcionário";
    }
    if (r.find("worker") != std::string::npos || r.find("construction") != std::string::npos) {
        return female ? "Trabalhadora" : "Trabalhador";
    }
    if (r.find("rural") != std::string::npos) {
        return female ? "Moradora do Interior" : "Morador do Interior";
    }
    if (r.find("medic") != std::string::npos || r.find("paramedic") != std::string::npos) {
        return female ? "Paramédica" : "Paramédico";
    }
    if (r.find("gang") != std::string::npos) {
        return "Membro de Gangue";
    }
    return female ? "Moradora" : "Morador";
}

float compute_target_score(const ScannedNPC& n, uint32_t sticky_short_id) {
    if (n.is_locked_on) {
        return -1200.0f + n.distance * 0.01f;
    }
    if (n.is_aimed) {
        return -1000.0f + n.distance * 0.01f;
    }
    const bool is_sticky = (sticky_short_id != 0 && n.handle.short_id() == sticky_short_id);
    const float sticky_mul = is_sticky ? 0.65f : 1.0f;

    // Tier 1: Direct forward camera cone (cone_dot >= 0.55 within 16m)
    if (n.cone_dot >= 0.55f && n.distance <= 16.0f) {
        return n.distance * (2.05f - n.cone_dot) * sticky_mul;
    }
    // Tier 2: Peripheral front hemisphere (cone_dot >= 0.20 within 9m)
    if (n.cone_dot >= 0.20f && n.distance <= 9.0f) {
        return (20.0f + n.distance * (2.35f - n.cone_dot)) * sticky_mul;
    }
    // Tier 3: Very close side/back (<= 2.4m) — ONLY if nobody is in front!
    if (n.distance <= 2.4f) {
        return (60.0f + n.distance * (2.5f - n.cone_dot)) * sticky_mul;
    }
    // Out of conversational cone (still tracked in nearby list for ambient street simulation)
    return 200.0f + n.distance - n.cone_dot * 4.0f;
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

PedModelLookup lookup_ped_model(uint64_t model_hash) {
    PedModelLookup out;
    if (model_hash == 0) return out;

    const auto* begin = std::begin(kPedModelTable);
    const auto* end = std::end(kPedModelTable);
    const auto* it = std::lower_bound(begin, end, model_hash, [](const PedModelMeta& e, uint64_t h) {
        return e.model < h;
    });
    if (it != end && it->model == model_hash) {
        out.found = true;
        const bool fem = (it->gender == 'f' || it->gender == 'F');
        out.gender = fem ? "female" : "male";
        if (it->age == 'y') out.age_bracket = "young";
        else if (it->age == 'o') out.age_bracket = "senior";
        else out.age_bracket = "adult";
        out.role = it->role ? it->role : "local";
        out.role_ptbr = translate_ped_role_ptbr(it->role, fem);
        out.named_story = it->named;
        return out;
    }

    // Balanced deterministic fallback when hash is unknown and native IS_PED_MALE isn't available
    uint32_t folded = static_cast<uint32_t>(model_hash ^ (model_hash >> 32) ^ (model_hash >> 17));
    bool fem = ((folded & 1u) != 0);
    out.gender = fem ? "female" : "male";
    out.role_ptbr = fem ? "Moradora" : "Morador";
    return out;
}

// GTA VI 1.0.2.1 weather table (including seasonal am_*_su / _w / _sp / _au hashes from Kerosene/ViceNET, MIT)
std::string weather_from_joaat32(uint32_t h, float rain_level) {
    struct Entry { const char* key; const char* ptbr; bool wet; };
    static constexpr Entry kWeathers[] = {
        {"sun", "Ensolarado", false}, {"sunny", "Ensolarado", false},
        {"am_sunny", "Ensolarado", false}, {"am_sunny_su", "Ensolarado", false},
        {"am_sunny_w", "Ensolarado", false}, {"am_sunny_sp", "Ensolarado", false}, {"am_sunny_au", "Ensolarado", false},
        {"clear", "Céu Limpo", false}, {"extrasunny", "Sol Forte", false}, {"highpressure", "Céu Aberto", false},
        {"am_clear", "Céu Limpo", false}, {"am_clear_cool", "Céu Limpo e Fresco", false},
        {"am_clear_su", "Céu Limpo", false}, {"am_clear_cool_su", "Céu Limpo", false},
        {"am_clear_w", "Céu Limpo", false}, {"am_clear_cooln_w", "Noite Fresca", false},
        {"am_clear_sp", "Céu Limpo", false}, {"am_clear_au", "Céu Limpo", false}, {"am_clear_cool_au", "Céu Limpo", false},
        {"am_highpressure", "Sol Forte", false}, {"am_highpressure_cool", "Tempo Firme", false},
        {"am_highpressure_su", "Sol Forte", false}, {"am_highpressure_w", "Tempo Firme", false},
        {"am_highpressure_sp", "Tempo Firme", false}, {"am_highpressure_au", "Tempo Firme", false},
        {"clouds", "Nublado", false}, {"cloudy", "Nublado", false}, {"overcast", "Encoberto", false}, {"overcastdark", "Céu Carregado", false},
        {"am_scattered_clouds", "Poucas Nuvens", false}, {"am_scattered_clouds_su", "Poucas Nuvens", false},
        {"am_scattered_cool_clouds_su", "Poucas Nuvens", false}, {"am_scattered_clouds_w", "Poucas Nuvens", false},
        {"am_scattered_clouds_sp", "Poucas Nuvens", false}, {"am_scattered_clouds_au", "Poucas Nuvens", false},
        {"am_clouds", "Nublado", false}, {"am_clouds_su", "Nublado", false}, {"am_clouds_sp", "Nublado", false}, {"am_clouds_au", "Nublado", false},
        {"am_mixed", "Parcialmente Nublado", false}, {"am_mixed_heavy", "Muitas Nuvens", false},
        {"am_mixed_su", "Parcialmente Nublado", false}, {"am_mixed_cool_su", "Parcialmente Nublado", false},
        {"am_mixed_heavy_su", "Muitas Nuvens", false}, {"am_mixed_w", "Parcialmente Nublado", false},
        {"am_mixed_sp", "Parcialmente Nublado", false}, {"am_mixed_au", "Parcialmente Nublado", false}, {"am_mixed_heavy_au", "Muitas Nuvens", false},
        {"am_overcast", "Encoberto", false}, {"am_overcast_light", "Encoberto Leve", false}, {"am_overcast_bright", "Encoberto Claro", false},
        {"am_overcast_su", "Encoberto", false}, {"am_overcast_bright_su", "Encoberto Claro", false},
        {"am_overcast_au", "Encoberto", false}, {"am_overcast_bright_au", "Encoberto Claro", false},
        {"am_convection", "Nuvens de Tempestade", false}, {"am_convection_su", "Nuvens de Tempestade", false},
        {"am_convection_w", "Nuvens de Tempestade", false}, {"am_convection_sp", "Nuvens de Tempestade", false}, {"am_convection_au", "Nuvens de Tempestade", false},
        {"drizzle", "Garoa", true}, {"am_drizzle", "Garoa", true}, {"am_drizzle_su", "Garoa", true},
        {"am_drizzle_w", "Garoa", true}, {"am_drizzle_sp", "Garoa", true}, {"am_drizzle_au", "Garoa", true},
        {"shower", "Pancadas de Chuva", true}, {"am_shower", "Pancadas de Chuva", true},
        {"am_shower_su", "Pancadas de Chuva", true}, {"am_shower_sp", "Pancadas de Chuva", true},
        {"am_shower_w", "Pancadas de Chuva", true}, {"am_shower_au", "Pancadas de Chuva", true},
        {"am_heavyshowera", "Chuva Forte", true}, {"am_heavyshowerb", "Chuva Forte", true},
        {"am_heavyshowera_su", "Chuva Forte", true}, {"am_heavyshowerb_su", "Chuva Forte", true},
        {"rain", "Chuva", true}, {"am_rain", "Chuva", true}, {"am_heavyrain", "Temporal", true},
        {"am_rain_su", "Chuva", true}, {"am_heavyrain_su", "Temporal", true},
        {"am_rain_sp", "Chuva", true}, {"am_heavyrain_sp", "Temporal", true},
        {"am_rain_au", "Chuva", true}, {"am_heavyrain_au", "Temporal", true},
        {"hail", "Granizo", true},
        {"thunder", "Trovoadas", true}, {"thunderstorm", "Tempestade", true},
        {"am_thunder", "Trovoadas", true}, {"am_thunder_lightning", "Raios e Trovões", true}, {"am_thunder_storm", "Tempestade", true},
        {"am_thunder_su", "Trovoadas", true}, {"am_thunder_lightning_su", "Raios e Trovões", true}, {"am_thunder_storm_su", "Tempestade", true},
        {"am_thunder_au", "Trovoadas", true}, {"am_thunder_lightning_au", "Raios e Trovões", true}, {"am_thunder_storm_au", "Tempestade", true},
        {"am_tropical_storm", "Tempestade Tropical", true}, {"am_tropical_storm_su", "Tempestade Tropical", true}, {"am_tropical_storm_au", "Tempestade Tropical", true},
        {"hurricane", "Furacão Tropical", true}, {"am_hurricane", "Furacão Tropical", true}, {"am_hurricane_au", "Furacão Tropical", true},
        {"wind", "Ventania", false}, {"sandstorm", "Ventania com Areia", false},
        {"fog", "Neblina", false}, {"foggy", "Nevoeiro", false}, {"misty", "Sereno", false}, {"smog", "Mormaço", false},
        {"am_haze", "Mormaço", false}, {"am_haze_su", "Mormaço", false}, {"am_veryhaze", "Mormaço Denso", false}, {"am_veryhaze_su", "Mormaço Denso", false},
        {"am_misty", "Sereno", false}, {"am_misty_su", "Sereno", false}, {"am_misty_w", "Sereno", false}, {"am_misty_sp", "Sereno", false}, {"am_misty_au", "Sereno", false},
        {"am_fog", "Neblina", false}, {"am_veryfoggy", "Nevoeiro Denso", false}, {"am_seafog", "Névoa Marítima", false},
        {"am_fog_w", "Neblina", false}, {"am_fog_sp", "Neblina", false}, {"am_fog_au", "Neblina", false},
        {"snow", "Frio Intenso", false}
    };
    const char* label = "Ensolarado";
    bool wet = false;
    for (const auto& e : kWeathers) {
        if (joaat32(e.key) == h) {
            label = e.ptbr;
            wet = e.wet;
            break;
        }
    }
    if (rain_level >= 0.0f) {
        if (rain_level < 0.05f && wet) return "Nublado";
        if (rain_level >= 0.45f && !wet) return "Temporal";
        if (rain_level >= 0.06f && !wet) return "Chuva";
    }
    return label;
}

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

std::string identify_protagonist_name(uint64_t model_hash) {
    if (model_hash == 0xC2EF4E3028B7EF11ull || model_hash == 0x6B13B6B43F959856ull) return "Jason";
    if (model_hash == 0x0D55AC9A19F4487Aull || model_hash == 0xFBF1DAE41545B75Dull) return "Lucia";
    return "Protagonista";
}

std::string lookup_scenario_ptbr(uint32_t scenario_hash) {
    if (scenario_hash == 0) return "";
    size_t lo = 0;
    size_t hi = sizeof(kScenariosTable) / sizeof(kScenariosTable[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kScenariosTable[mid].hash < scenario_hash) lo = mid + 1;
        else hi = mid;
    }
    if (lo < sizeof(kScenariosTable) / sizeof(kScenariosTable[0]) && kScenariosTable[lo].hash == scenario_hash) {
        return kScenariosTable[lo].name;
    }
    return "";
}

std::string lookup_weapon_name(uint32_t weapon_hash) {
    if (weapon_hash == 0 || weapon_hash == joaat32("WEAPON_UNARMED")) return "Desarmado";
    size_t lo = 0;
    size_t hi = sizeof(kWeaponsTable) / sizeof(kWeaponsTable[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kWeaponsTable[mid].hash < weapon_hash) lo = mid + 1;
        else hi = mid;
    }
    if (lo < sizeof(kWeaponsTable) / sizeof(kWeaponsTable[0]) && kWeaponsTable[lo].hash == weapon_hash) {
        return kWeaponsTable[lo].name;
    }
    return "Armado";
}

std::vector<int> collect_group_listener_indices(const std::vector<ScannedNPC>& nearby, float max_dist_m, float min_cone, int max_count) {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(nearby.size()); ++i) {
        const auto& n = nearby[i];
        if (n.distance <= max_dist_m && (n.cone_dot >= min_cone || n.is_aimed || n.is_locked_on || n.distance <= 3.0f)) {
            out.push_back(i);
            if (static_cast<int>(out.size()) >= max_count) break;
        }
    }
    return out;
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

int select_and_rank_targets(std::vector<ScannedNPC>& nearby, uint32_t sticky_short_id) {
    if (nearby.empty()) return -1;
    for (auto& n : nearby) {
        n.target_score = compute_target_score(n, sticky_short_id);
    }
    std::sort(nearby.begin(), nearby.end(), [](const ScannedNPC& a, const ScannedNPC& b) {
        if (std::fabs(a.target_score - b.target_score) > 0.001f) {
            return a.target_score < b.target_score;
        }
        return a.distance < b.distance;
    });
    if (nearby.size() > 12) {
        nearby.resize(12);
    }
    // Only select a conversational target if they passed Tier 1, Tier 2, or Tier 3 (< 100.0f)
    if (nearby[0].target_score < 100.0f) {
        return 0;
    }
    return -1;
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

bool WorldScanner::safe_invoke(uint64_t hash, vise_native_ctx_v1& ctx, const char* debug_name) const {
    if (!host_ || !host_->invoke_native || hash == 0) return false;
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        if (std::find(dead_natives_.begin(), dead_natives_.end(), hash) != dead_natives_.end()) {
            return false;
        }
    }
    ctx.size = sizeof(vise_native_ctx_v1);
    int32_t rc = host_->invoke_native(host_->ctx, hash, &ctx);
    if (rc == VISE_OK) return true;

    // Circuit breaker: if a native trampoline ever faults in VISE, disable that native hash immediately
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        if (std::find(dead_natives_.begin(), dead_natives_.end(), hash) == dead_natives_.end()) {
            dead_natives_.push_back(hash);
            if (host_->log) {
                char msg[192];
                std::snprintf(msg, sizeof(msg), "[LeonidaAlive] Circuit-breaker desativou native 0x%016llX (%s) rc=%d",
                    static_cast<unsigned long long>(hash), debug_name ? debug_name : "?", rc);
                host_->log(host_->ctx, VISE_LOG_WARN, sv(msg));
            }
        }
    }
    return false;
}

bool WorldScanner::does_entity_exist(const EntityHandle16& ent) const {
    if (!ent.valid()) return false;
    if (!fn_does_exist_) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = ent.lo;
    ctx.args[1] = ent.hi;
    return safe_invoke(fn_does_exist_, ctx, "DOES_ENTITY_EXIST") && ctx.return_count >= 1 && ctx.returns[0] != 0;
}

bool WorldScanner::is_protected_ped(const EntityHandle16& ped) const {
    if (!does_entity_exist(ped)) return true;
    if (fn_entity_model_) {
        vise_native_ctx_v1 mc{};
        mc.arg_count = 2;
        mc.args[0] = ped.lo;
        mc.args[1] = ped.hi;
        if (safe_invoke(fn_entity_model_, mc, "GET_ENTITY_MODEL") && mc.return_count >= 1) {
            if (is_protagonist_model(mc.returns[0])) return true;
            PedModelLookup lk = lookup_ped_model(mc.returns[0]);
            if (lk.found && lk.named_story) return true;
        }
    }
    if (fn_is_mission_entity_) {
        vise_native_ctx_v1 me{};
        me.arg_count = 2;
        me.args[0] = ped.lo;
        me.args[1] = ped.hi;
        if (safe_invoke(fn_is_mission_entity_, me, "IS_ENTITY_A_MISSION_ENTITY") && me.return_count >= 1 && me.returns[0] != 0) {
            return true;
        }
    }
    return false;
}

bool WorldScanner::is_ped_male_cached(uint32_t short_id, const EntityHandle16& ped) const {
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        for (const auto& n : last_nearby_) {
            if (n.handle.short_id() == short_id || n.handle == ped) {
                return n.gender != "female";
            }
        }
    }
    if (does_entity_exist(ped) && fn_entity_model_) {
        vise_native_ctx_v1 mc{};
        mc.arg_count = 2;
        mc.args[0] = ped.lo;
        mc.args[1] = ped.hi;
        if (safe_invoke(fn_entity_model_, mc, "GET_ENTITY_MODEL") && mc.return_count >= 1) {
            PedModelLookup lk = lookup_ped_model(mc.returns[0]);
            if (lk.found) return lk.gender != "female";
        }
    }
    if (does_entity_exist(ped) && fn_is_ped_male_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = ped.lo;
        ctx.args[1] = ped.hi;
        if (safe_invoke(fn_is_ped_male_, ctx, "IS_PED_MALE") && ctx.return_count >= 1) {
            return ctx.returns[0] != 0;
        }
    }
    return true;
}

bool WorldScanner::get_entity_coords(const EntityHandle16& ent, audio::Vec3& out) const {
    if (!does_entity_exist(ent) || !fn_entity_coords_) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 3;
    ctx.args[0] = ent.lo;
    ctx.args[1] = ent.hi;
    ctx.args[2] = 0; // alive check = FALSE (matches LeonidaVoices coords())
    if (!safe_invoke(fn_entity_coords_, ctx, "GET_ENTITY_COORDS") || ctx.return_count < 2) return false;
    unpack_v3(ctx.returns, out);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool WorldScanner::get_ped_head_coords(const EntityHandle16& ped, audio::Vec3& out) const {
    // Safe mouth offset (+0.62m Z over ped root) — 100% avoids LOD/unloaded skeleton bone crashes!
    if (!get_entity_coords(ped, out)) return false;
    out.z += 0.62f;
    return true;
}

EntityHandle16 WorldScanner::find_by_short_id(uint32_t short_id) const {
    if (short_id == 0) return {};
    EntityHandle16 found{};
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        for (const auto& n : last_nearby_) {
            if (n.handle.short_id() == short_id) {
                found = n.handle;
                break;
            }
        }
    }
    if (found.valid() && does_entity_exist(found)) return found;
    return {};
}

EntityHandle16 WorldScanner::find_by_signature(const std::string& sig) const {
    if (sig.empty()) return {};
    EntityHandle16 found{};
    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        for (const auto& n : last_nearby_) {
            if (n.signature == sig) {
                found = n.handle;
                break;
            }
        }
    }
    if (found.valid() && does_entity_exist(found)) return found;
    return {};
}

int WorldScanner::get_vehicle_max_passengers(const EntityHandle16& veh) const {
    if (!does_entity_exist(veh) || !fn_veh_max_pass_) return 3;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = veh.lo;
    ctx.args[1] = veh.hi;
    if (safe_invoke(fn_veh_max_pass_, ctx, "GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS") && ctx.return_count >= 1) {
        int m = static_cast<int>(ctx.returns[0]);
        if (m >= 1 && m <= 12) return m;
    }
    return 3;
}

EntityHandle16 WorldScanner::find_player_or_nearby_vehicle(const WorldSample& world) const {
    if (!does_entity_exist(world.player_ped)) return {};

    // 1. Player's active vehicle via verified 1.0.2.1 PED::GET_VEHICLE_PED_IS_USING (h,b->h = 3 slots)
    if (fn_veh_ped_using_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 3;
        ctx.args[0] = world.player_ped.lo;
        ctx.args[1] = world.player_ped.hi;
        ctx.args[2] = 0;
        if (safe_invoke(fn_veh_ped_using_, ctx, "GET_VEHICLE_PED_IS_USING") && ctx.return_count >= 2) {
            EntityHandle16 veh{ctx.returns[0], ctx.returns[1]};
            if (does_entity_exist(veh)) return veh;
        }
    }

    // 2. Itemset scan for vehicles within 18m (kind = 2)
    if (fn_create_itemset_ && fn_entities_near_pt_ && fn_get_itemset_size_ &&
        fn_get_indexed_item_ && fn_veh_from_item_ && fn_destroy_itemset_) {
        vise_native_ctx_v1 cset{};
        cset.arg_count = 1;
        cset.args[0] = 1;
        if (safe_invoke(fn_create_itemset_, cset, "CREATE_ITEMSET") && cset.return_count >= 1) {
            int32_t set_id = static_cast<int32_t>(cset.returns[0]);
            EntityHandle16 best{};
            float best_d2 = 1e9f;

            vise_native_ctx_v1 near_ctx{};
            near_ctx.arg_count = 5;
            pack_v3(&near_ctx.args[0], world.player_pos.x, world.player_pos.y, world.player_pos.z);
            near_ctx.args[2] = pack_f32(18.0f);
            near_ctx.args[3] = static_cast<uint64_t>(set_id);
            near_ctx.args[4] = 2; // vehicles
            if (safe_invoke(fn_entities_near_pt_, near_ctx, "_GET_ENTITIES_NEAR_POINT")) {
                vise_native_ctx_v1 sz{};
                sz.arg_count = 1;
                sz.args[0] = static_cast<uint64_t>(set_id);
                if (safe_invoke(fn_get_itemset_size_, sz, "GET_ITEMSET_SIZE") && sz.return_count >= 1) {
                    int count = std::min(static_cast<int>(sz.returns[0]), 24);
                    for (int i = 0; i < count; ++i) {
                        vise_native_ctx_v1 gi{};
                        gi.arg_count = 2;
                        gi.args[0] = static_cast<uint64_t>(i);
                        gi.args[1] = static_cast<uint64_t>(set_id);
                        if (!safe_invoke(fn_get_indexed_item_, gi, "GET_INDEXED_ITEM_IN_ITEMSET") || gi.return_count < 1) continue;

                        vise_native_ctx_v1 gv{};
                        gv.arg_count = 1;
                        gv.args[0] = gi.returns[0];
                        if (!safe_invoke(fn_veh_from_item_, gv, "_GET_VEHICLE_FROM_INDEXED_ITEM") || gv.return_count < 2) continue;
                        EntityHandle16 v{gv.returns[0], gv.returns[1]};
                        audio::Vec3 vp{};
                        if (does_entity_exist(v) && get_entity_coords(v, vp)) {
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
            safe_invoke(fn_destroy_itemset_, dset, "DESTROY_ITEMSET");
            if (best.valid()) return best;
        }
    }

    // 3. Fallback VEHICLE::GET_CLOSEST_VEHICLE (v3,f32,u64,i32->h = 5 slots)
    if (fn_closest_veh_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 5;
        pack_v3(&ctx.args[0], world.player_pos.x, world.player_pos.y, world.player_pos.z);
        ctx.args[2] = pack_f32(18.0f);
        ctx.args[3] = 0;
        ctx.args[4] = 70;
        if (safe_invoke(fn_closest_veh_, ctx, "GET_CLOSEST_VEHICLE") && ctx.return_count >= 2) {
            EntityHandle16 v{ctx.returns[0], ctx.returns[1]};
            if (does_entity_exist(v)) return v;
        }
    }
    return {};
}

WorldSample WorldScanner::sample(uint32_t sticky_target_short_id) {
    WorldSample s;
    if (!host_) return s;

    if (!resolved_) {
        fn_player_ped_id_    = resolve("PLAYER::PLAYER_PED_ID");
        fn_player_index_     = resolve("PLAYER::GET_PLAYER_INDEX");
        fn_wanted_level_     = resolve("PLAYER::GET_PLAYER_WANTED_LEVEL");
        fn_aimed_entity_     = resolve("PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT");
        fn_is_aiming_at_     = resolve("PLAYER::IS_PLAYER_FREE_AIMING_AT_ENTITY");
        fn_cam_coord_        = resolve("CAMERA::GET_FINAL_RENDERED_CAM_COORD");
        if (!fn_cam_coord_) fn_cam_coord_ = resolve("CAMERA::GET_GAMEPLAY_CAM_COORD");
        fn_does_exist_       = resolve("ENTITY::DOES_ENTITY_EXIST");
        fn_entity_coords_    = resolve("ENTITY::GET_ENTITY_COORDS");
        fn_entity_fwd_       = resolve("ENTITY::GET_ENTITY_FORWARD_VECTOR");
        fn_entity_model_     = resolve("ENTITY::GET_ENTITY_MODEL");
        fn_is_entity_ped_    = resolve("ENTITY::IS_ENTITY_A_PED");
        fn_is_entity_veh_    = resolve("ENTITY::IS_ENTITY_A_VEHICLE");
        fn_is_entity_visible_= resolve("ENTITY::IS_ENTITY_VISIBLE");
        fn_is_mission_entity_= resolve("ENTITY::IS_ENTITY_A_MISSION_ENTITY");
        fn_create_itemset_   = resolve("ITEMSETS::CREATE_ITEMSET");
        fn_destroy_itemset_  = resolve("ITEMSETS::DESTROY_ITEMSET");
        fn_get_itemset_size_ = resolve("ITEMSETS::GET_ITEMSET_SIZE");
        fn_get_indexed_item_ = resolve("ITEMSETS::GET_INDEXED_ITEM_IN_ITEMSET");
        fn_entities_near_pt_ = resolve("ENTITY::_GET_ENTITIES_NEAR_POINT");
        fn_ped_from_item_    = resolve("MISC::_GET_PED_FROM_INDEXED_ITEM");
        fn_veh_from_item_    = resolve("MISC::_GET_VEHICLE_FROM_INDEXED_ITEM");
        fn_closest_ped_      = resolve("PED::GET_CLOSEST_PED");
        fn_is_ped_human_     = resolve("PED::IS_PED_HUMAN");
        fn_is_ped_player_    = resolve("PED::IS_PED_A_PLAYER");
        fn_is_ped_male_      = resolve("PED::IS_PED_MALE");
        fn_is_ped_dead_      = resolve("PED::IS_PED_DEAD_OR_DYING");
        fn_is_ped_in_veh_    = resolve("PED::IS_PED_IN_ANY_VEHICLE");
        fn_is_ped_shooting_  = resolve("PED::IS_PED_SHOOTING");
        fn_is_ped_melee_     = resolve("PED::IS_PED_IN_MELEE_COMBAT");
        fn_veh_ped_using_    = resolve("PED::GET_VEHICLE_PED_IS_USING");
        fn_veh_max_pass_     = resolve("VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS");
        fn_closest_veh_      = resolve("VEHICLE::GET_CLOSEST_VEHICLE");
        fn_clock_hours_      = resolve("CLOCK::GET_CLOCK_HOURS");
        fn_clock_minutes_    = resolve("CLOCK::GET_CLOCK_MINUTES");
        fn_curr_weather_     = resolve("MISC::GET_CURR_WEATHER_STATE");
        fn_prev_weather_     = resolve("MISC::GET_PREV_WEATHER_TYPE_HASH_NAME");
        fn_next_weather_     = resolve("MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME");
        fn_rain_level_       = resolve("MISC::GET_RAIN_LEVEL");
        resolved_ = (fn_player_ped_id_ != 0 && fn_does_exist_ != 0);
    }

    if (fn_player_ped_id_) {
        vise_native_ctx_v1 ctx{};
        if (safe_invoke(fn_player_ped_id_, ctx, "PLAYER_PED_ID") && ctx.return_count >= 2) {
            s.player_ped.lo = ctx.returns[0];
            s.player_ped.hi = ctx.returns[1];
        }
    }
    if (!does_entity_exist(s.player_ped)) return s;

    if (!get_entity_coords(s.player_ped, s.player_pos)) return s;
    s.zone = resolve_leonida_zone(s.player_pos.x, s.player_pos.y);

    // Pause / Cutscene / Loading / Fade / Mobile Phone gating (prevents stale HUD overlap)
    bool timer_frozen = false;
    if (fn_game_timer_) {
        vise_native_ctx_v1 tc{};
        if (safe_invoke(fn_game_timer_, tc, "GET_GAME_TIMER") && tc.return_count >= 1) {
            uint32_t gt = static_cast<uint32_t>(tc.returns[0]);
            if (gt == last_game_timer_) ++timer_still_ticks_;
            else timer_still_ticks_ = 0;
            last_game_timer_ = gt;
            timer_frozen = (timer_still_ticks_ >= 3);
        }
    }
    auto bool0 = [&](uint64_t fn, const char* dbg) -> bool {
        if (!fn) return false;
        vise_native_ctx_v1 c{};
        return safe_invoke(fn, c, dbg) && c.return_count >= 1 && c.returns[0] != 0;
    };
    const bool pause_flags = bool0(fn_pause_flags_, "_GET_PAUSE_STATE_FLAGS");
    const bool loading_act = bool0(fn_loading_screen_, "GET_IS_LOADING_SCREEN_ACTIVE");
    const bool cutscene_act = bool0(fn_cutscene_playing_, "_IS_CUTSCENE_PLAYING");
    const bool faded_out = bool0(fn_screen_faded_out_, "IS_SCREEN_FADED_OUT") || bool0(fn_screen_fading_out_, "IS_SCREEN_FADING_OUT");
    s.ui_blocked = timer_frozen || pause_flags || loading_act || cutscene_act || faded_out;

    if (fn_phone_active_) {
        vise_native_ctx_v1 c{};
        c.arg_count = 2;
        c.args[0] = s.player_ped.lo;
        c.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_phone_active_, c, "_IS_PED_MOBILE_PHONE_ACTIVE") && c.return_count >= 1 && c.returns[0] != 0) {
            s.phone_open = true;
        }
    }
    if (!s.phone_open && fn_phone_task_) {
        vise_native_ctx_v1 c{};
        c.arg_count = 3;
        c.args[0] = s.player_ped.lo;
        c.args[1] = s.player_ped.hi;
        c.args[2] = 0;
        if (safe_invoke(fn_phone_task_, c, "IS_PED_RUNNING_MOBILE_PHONE_TASK") && c.return_count >= 1 && c.returns[0] != 0) {
            s.phone_open = true;
        }
    }

    // Player "Eyes" telemetry: protagonist, speed, interior, weapon, combat state
    if (fn_entity_model_) {
        vise_native_ctx_v1 pc{};
        pc.arg_count = 2;
        pc.args[0] = s.player_ped.lo;
        pc.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_entity_model_, pc, "GET_ENTITY_MODEL_PLAYER") && pc.return_count >= 1) {
            s.protagonist = identify_protagonist_name(pc.returns[0]);
        }
    }
    if (fn_entity_speed_) {
        vise_native_ctx_v1 sc{};
        sc.arg_count = 2;
        sc.args[0] = s.player_ped.lo;
        sc.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_entity_speed_, sc, "GET_ENTITY_SPEED") && sc.return_count >= 1) {
            float sp = 0.0f;
            std::memcpy(&sp, &sc.returns[0], 4);
            if (std::isfinite(sp) && sp >= 0.0f && sp < 200.0f) s.player_speed = sp;
        }
    }
    if (fn_interior_from_ent_) {
        vise_native_ctx_v1 ic{};
        ic.arg_count = 2;
        ic.args[0] = s.player_ped.lo;
        ic.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_interior_from_ent_, ic, "GET_INTERIOR_FROM_ENTITY") && ic.return_count >= 1) {
            s.indoors = (static_cast<int32_t>(ic.returns[0]) != 0);
        }
    }
    if (fn_is_ped_armed_) {
        vise_native_ctx_v1 ac{};
        ac.arg_count = 3;
        ac.args[0] = s.player_ped.lo;
        ac.args[1] = s.player_ped.hi;
        ac.args[2] = 6;
        if (safe_invoke(fn_is_ped_armed_, ac, "IS_PED_ARMED") && ac.return_count >= 1 && ac.returns[0] != 0) {
            if (fn_selected_weapon_) {
                vise_native_ctx_v1 wc{};
                wc.arg_count = 2;
                wc.args[0] = s.player_ped.lo;
                wc.args[1] = s.player_ped.hi;
                if (safe_invoke(fn_selected_weapon_, wc, "GET_SELECTED_PED_WEAPON") && wc.return_count >= 1) {
                    s.player_weapon = lookup_weapon_name(static_cast<uint32_t>(wc.returns[0]));
                } else {
                    s.player_weapon = "Armado";
                }
            } else {
                s.player_weapon = "Armado";
            }
        }
    }
    if (fn_is_ped_combat_) {
        vise_native_ctx_v1 cc{};
        cc.arg_count = 4;
        cc.args[0] = s.player_ped.lo;
        cc.args[1] = s.player_ped.hi;
        cc.args[2] = 0;
        cc.args[3] = 0;
        if (safe_invoke(fn_is_ped_combat_, cc, "IS_PED_IN_COMBAT") && cc.return_count >= 1) {
            s.player_in_combat = (cc.returns[0] != 0);
        }
    }

    // Real GTA VI 1.0.2.1 weather + rain level lookup (LeonidaVoices world.inc pattern)
    float rain = -1.0f;
    if (fn_rain_level_) {
        vise_native_ctx_v1 rc{};
        if (safe_invoke(fn_rain_level_, rc, "GET_RAIN_LEVEL") && rc.return_count >= 1) {
            float rv = 0.0f;
            std::memcpy(&rv, &rc.returns[0], 4);
            if (std::isfinite(rv) && rv >= 0.0f && rv <= 1.0f) rain = rv;
        }
    }
    uint32_t weather_hash = 0;
    if (fn_curr_weather_) {
        alignas(16) uint64_t wp[2]{};
        alignas(16) uint64_t wn[2]{};
        alignas(16) float wm[4]{};
        vise_native_ctx_v1 wc{};
        wc.arg_count = 3;
        wc.args[0] = reinterpret_cast<uint64_t>(wp);
        wc.args[1] = reinterpret_cast<uint64_t>(wn);
        wc.args[2] = reinterpret_cast<uint64_t>(wm);
        if (safe_invoke(fn_curr_weather_, wc, "GET_CURR_WEATHER_STATE")) {
            bool mix_ok = std::isfinite(wm[0]) && wm[0] >= 0.0f && wm[0] <= 1.0f;
            weather_hash = static_cast<uint32_t>((mix_ok && wm[0] >= 0.5f && wn[0] != 0) ? wn[0] : wp[0]);
        }
    }
    if (weather_hash == 0 && fn_prev_weather_) {
        vise_native_ctx_v1 wx{};
        if (safe_invoke(fn_prev_weather_, wx, "GET_PREV_WEATHER_TYPE_HASH_NAME") && wx.return_count >= 1 && wx.returns[0] != 0) {
            weather_hash = static_cast<uint32_t>(wx.returns[0]);
        } else if (fn_next_weather_ && safe_invoke(fn_next_weather_, wx, "GET_NEXT_WEATHER_TYPE_HASH_NAME") && wx.return_count >= 1 && wx.returns[0] != 0) {
            weather_hash = static_cast<uint32_t>(wx.returns[0]);
        }
    }
    if (weather_hash != 0) {
        s.weather = weather_from_joaat32(weather_hash, rain);
    }

    // Camera forward vector without radian/degree ambiguity (LeonidaVoices pickTarget() method):
    // 3rd person: normalized(player_pos - final_cam_pos); 1st person: GET_ENTITY_FORWARD_VECTOR(player_ped).
    bool have_cam = false;
    if (fn_cam_coord_) {
        vise_native_ctx_v1 ctx{};
        if (safe_invoke(fn_cam_coord_, ctx, "GET_FINAL_RENDERED_CAM_COORD") && ctx.return_count >= 2) {
            unpack_v3(ctx.returns, s.cam_pos);
            have_cam = std::isfinite(s.cam_pos.x) && std::isfinite(s.cam_pos.y);
        }
    }
    if (!have_cam) s.cam_pos = s.player_pos;

    float fx = s.player_pos.x - s.cam_pos.x;
    float fy = s.player_pos.y - s.cam_pos.y;
    float flen = std::sqrt(fx * fx + fy * fy);
    if (flen < 0.55f && fn_entity_fwd_) {
        vise_native_ctx_v1 fc{};
        fc.arg_count = 2;
        fc.args[0] = s.player_ped.lo;
        fc.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_entity_fwd_, fc, "GET_ENTITY_FORWARD_VECTOR") && fc.return_count >= 2) {
            audio::Vec3 fv{};
            unpack_v3(fc.returns, fv);
            fx = fv.x;
            fy = fv.y;
            flen = std::sqrt(fx * fx + fy * fy);
        }
    }
    if (flen > 0.001f) {
        s.cam_fwd_x = fx / flen;
        s.cam_fwd_y = fy / flen;
    }

    if (fn_is_ped_shooting_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = s.player_ped.lo;
        ctx.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_is_ped_shooting_, ctx, "IS_PED_SHOOTING") && ctx.return_count >= 1) {
            s.player_shooting = (ctx.returns[0] != 0);
        }
    }
    if (fn_is_ped_melee_) {
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = s.player_ped.lo;
        ctx.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_is_ped_melee_, ctx, "IS_PED_IN_MELEE_COMBAT") && ctx.return_count >= 1) {
            s.player_melee = (ctx.returns[0] != 0);
        }
    }

    // Verified GTA VI 1.0.2.1 signature: GET_PLAYER_WANTED_LEVEL(Entity playerPed) -> 2 slots!
    if (fn_wanted_level_) {
        vise_native_ctx_v1 wl{};
        wl.arg_count = 2;
        wl.args[0] = s.player_ped.lo;
        wl.args[1] = s.player_ped.hi;
        if (safe_invoke(fn_wanted_level_, wl, "GET_PLAYER_WANTED_LEVEL") && wl.return_count >= 1) {
            int w = static_cast<int>(wl.returns[0]);
            if (w >= 0 && w <= 6) s.wanted_level = w;
        }
    }

    if (fn_clock_hours_ && fn_clock_minutes_) {
        vise_native_ctx_v1 ch{}, cm{};
        int hh = 12, mm = 0;
        if (safe_invoke(fn_clock_hours_, ch, "GET_CLOCK_HOURS") && ch.return_count >= 1) hh = static_cast<int>(ch.returns[0]);
        if (safe_invoke(fn_clock_minutes_, cm, "GET_CLOCK_MINUTES") && cm.return_count >= 1) mm = static_cast<int>(cm.returns[0]);
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", ((hh % 24) + 24) % 24, ((mm % 60) + 60) % 60);
        s.game_time = tbuf;
    }

    EntityHandle16 aimed{};
    EntityHandle16 locked{};
    int player_idx = 0;
    bool have_pidx = false;
    if (fn_player_index_) {
        vise_native_ctx_v1 pid{};
        if (safe_invoke(fn_player_index_, pid, "GET_PLAYER_INDEX") && pid.return_count >= 1) {
            player_idx = static_cast<int>(pid.returns[0]);
            have_pidx = true;
        }
    }
    if (have_pidx && fn_aimed_entity_) {
        alignas(16) uint64_t out_ent[4]{};
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = static_cast<uint64_t>(player_idx);
        ctx.args[1] = reinterpret_cast<uint64_t>(out_ent);
        if (safe_invoke(fn_aimed_entity_, ctx, "GET_ENTITY_PLAYER_IS_FREE_AIMING_AT") && ctx.return_count >= 1 && ctx.returns[0] != 0) {
            EntityHandle16 cand{out_ent[0], out_ent[1]};
            if (does_entity_exist(cand)) aimed = cand;
        }
    }
    // Mouse2 lock-on / native prompt focus detection
    if (fn_prompt_target_) {
        vise_native_ctx_v1 ctx{};
        if (safe_invoke(fn_prompt_target_, ctx, "_GET_PROMPT_TARGET_ENTITY") && ctx.return_count >= 2) {
            EntityHandle16 cand{ctx.returns[0], ctx.returns[1]};
            if (does_entity_exist(cand)) locked = cand;
        }
    }
    if (!locked.valid() && have_pidx && fn_target_entity_) {
        alignas(16) uint64_t out_ent[4]{};
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = static_cast<uint64_t>(player_idx);
        ctx.args[1] = reinterpret_cast<uint64_t>(out_ent);
        if (safe_invoke(fn_target_entity_, ctx, "GET_PLAYER_TARGET_ENTITY") && ctx.return_count >= 1 && ctx.returns[0] != 0) {
            EntityHandle16 cand{out_ent[0], out_ent[1]};
            if (does_entity_exist(cand)) locked = cand;
        }
    }
    if (!locked.valid() && have_pidx && fn_interact_target_) {
        alignas(16) uint64_t out_ent[4]{};
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 4;
        ctx.args[0] = static_cast<uint64_t>(player_idx);
        ctx.args[1] = reinterpret_cast<uint64_t>(out_ent);
        ctx.args[2] = 0;
        ctx.args[3] = 0;
        if (safe_invoke(fn_interact_target_, ctx, "GET_PLAYER_INTERACTION_TARGET_ENTITY") && ctx.return_count >= 1 && ctx.returns[0] != 0) {
            EntityHandle16 cand{out_ent[0], out_ent[1]};
            if (does_entity_exist(cand)) locked = cand;
        }
    }

    auto flag_h = [&](uint64_t fn, const EntityHandle16& h, const char* dbg) -> bool {
        if (!fn) return true;
        vise_native_ctx_v1 ctx{};
        ctx.arg_count = 2;
        ctx.args[0] = h.lo;
        ctx.args[1] = h.hi;
        return safe_invoke(fn, ctx, dbg) && ctx.return_count >= 1 && ctx.returns[0] != 0;
    };

    auto inspect_ped = [&](const EntityHandle16& h, bool is_aim) {
        if (!h.valid() || h == s.player_ped) return;
        for (const auto& existing : s.nearby) {
            if (existing.handle == h) return;
        }
        if (!does_entity_exist(h)) return;
        if (fn_is_entity_ped_ && !flag_h(fn_is_entity_ped_, h, "IS_ENTITY_A_PED")) return;
        if (fn_is_ped_human_ && !flag_h(fn_is_ped_human_, h, "IS_PED_HUMAN")) return;
        if (fn_is_entity_visible_ && !flag_h(fn_is_entity_visible_, h, "IS_ENTITY_VISIBLE")) return;
        if (fn_is_ped_player_ && flag_h(fn_is_ped_player_, h, "IS_PED_A_PLAYER")) return;

        uint64_t model_h = 0;
        if (fn_entity_model_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 2;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            if (safe_invoke(fn_entity_model_, ctx, "GET_ENTITY_MODEL") && ctx.return_count >= 1) {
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
            if (safe_invoke(fn_is_ped_dead_, ctx, "IS_PED_DEAD_OR_DYING") && ctx.return_count >= 1 && ctx.returns[0] != 0) return;
        }

        ScannedNPC npc;
        npc.handle = h;
        npc.model_hash = model_h;
        npc.is_locked_on = (locked.valid() && h == locked);
        npc.is_aimed = is_aim || npc.is_locked_on || (aimed.valid() && h == aimed);
        if (!npc.is_aimed && have_pidx && fn_is_aiming_at_) {
            vise_native_ctx_v1 ac{};
            ac.arg_count = 3;
            ac.args[0] = static_cast<uint64_t>(player_idx);
            ac.args[1] = h.lo;
            ac.args[2] = h.hi;
            if (safe_invoke(fn_is_aiming_at_, ac, "IS_PLAYER_FREE_AIMING_AT_ENTITY") && ac.return_count >= 1 && ac.returns[0] != 0) {
                npc.is_aimed = true;
            }
        }

        if (!get_entity_coords(h, npc.pos)) return;

        float dx = npc.pos.x - s.player_pos.x;
        float dy = npc.pos.y - s.player_pos.y;
        float dz = npc.pos.z - s.player_pos.z;
        npc.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!npc.is_aimed && npc.distance > 30.0f) return;

        // Cone dot relative to player->ped direction vs camera forward direction (exact LeonidaVoices pickTarget formula)
        float d2d = std::sqrt(dx * dx + dy * dy);
        if (d2d > 0.1f) {
            npc.cone_dot = (dx / d2d) * s.cam_fwd_x + (dy / d2d) * s.cam_fwd_y;
        } else {
            npc.cone_dot = 1.0f;
        }

        // Primary gender & archetype lookup via 1,492-entry GTA VI peds_table.inc; IS_PED_MALE only as fallback!
        PedModelLookup ml = lookup_ped_model(model_h);
        if (ml.found) {
            npc.gender = ml.gender;
            npc.age_bracket = ml.age_bracket;
            npc.role_ptbr = ml.role_ptbr;
            npc.named_story = ml.named_story;
        } else if (fn_is_ped_male_) {
            bool male = flag_h(fn_is_ped_male_, h, "IS_PED_MALE");
            npc.gender = male ? "male" : "female";
            npc.age_bracket = "adult";
            npc.role_ptbr = male ? "Morador" : "Moradora";
        } else {
            npc.gender = ml.gender;
            npc.age_bracket = ml.age_bracket;
            npc.role_ptbr = ml.role_ptbr;
        }

        if (fn_is_ped_in_veh_) {
            vise_native_ctx_v1 ctx{};
            ctx.arg_count = 5;
            ctx.args[0] = h.lo;
            ctx.args[1] = h.hi;
            ctx.args[2] = 0;
            ctx.args[3] = 0;
            ctx.args[4] = 0;
            if (safe_invoke(fn_is_ped_in_veh_, ctx, "IS_PED_IN_ANY_VEHICLE") && ctx.return_count >= 1) {
                npc.in_vehicle = (ctx.returns[0] != 0);
            }
        }

        npc.signature = build_stable_npc_signature(npc.model_hash, npc.gender, npc.handle);
        npc.display_name = resolve_name(npc.signature, npc.gender);

        if (npc.in_vehicle) {
            npc.activity = "Em um veículo";
        } else if (fn_using_scenario_ && fn_scenario_type_) {
            vise_native_ctx_v1 uc{};
            uc.arg_count = 3; // PED::IS_PED_USING_ANY_SCENARIO(Entity, BOOL) -> 3 slots
            uc.args[0] = h.lo;
            uc.args[1] = h.hi;
            uc.args[2] = 0;
            if (safe_invoke(fn_using_scenario_, uc, "IS_PED_USING_ANY_SCENARIO") && uc.return_count >= 1 && uc.returns[0] != 0) {
                vise_native_ctx_v1 st{};
                st.arg_count = 2;
                st.args[0] = h.lo;
                st.args[1] = h.hi;
                if (safe_invoke(fn_scenario_type_, st, "GET_SCENARIO_POINT_TYPE_PED_IS_USING") && st.return_count >= 1) {
                    npc.activity = lookup_scenario_ptbr(static_cast<uint32_t>(st.returns[0]));
                }
            }
        }
        s.nearby.push_back(std::move(npc));
    };

    if (locked.valid()) {
        inspect_ped(locked, true);
    }
    if (aimed.valid() && aimed != locked) {
        inspect_ped(aimed, true);
    }

    // Primary Multi-NPC discovery via live-verified GTA VI 1.0.2.1 ITEMSETS + ENTITY::_GET_ENTITIES_NEAR_POINT
    if (fn_create_itemset_ && fn_entities_near_pt_ && fn_get_itemset_size_ &&
        fn_get_indexed_item_ && fn_ped_from_item_ && fn_destroy_itemset_) {
        vise_native_ctx_v1 cset{};
        cset.arg_count = 1;
        cset.args[0] = 1;
        if (safe_invoke(fn_create_itemset_, cset, "CREATE_ITEMSET") && cset.return_count >= 1) {
            int32_t set_id = static_cast<int32_t>(cset.returns[0]);

            vise_native_ctx_v1 near_ctx{};
            near_ctx.arg_count = 5;
            pack_v3(&near_ctx.args[0], s.player_pos.x, s.player_pos.y, s.player_pos.z);
            near_ctx.args[2] = pack_f32(28.0f);
            near_ctx.args[3] = static_cast<uint64_t>(set_id);
            near_ctx.args[4] = 1; // PED_TYPE = 1
            if (safe_invoke(fn_entities_near_pt_, near_ctx, "_GET_ENTITIES_NEAR_POINT")) {
                vise_native_ctx_v1 sz{};
                sz.arg_count = 1;
                sz.args[0] = static_cast<uint64_t>(set_id);
                if (safe_invoke(fn_get_itemset_size_, sz, "GET_ITEMSET_SIZE") && sz.return_count >= 1) {
                    int total = std::min(static_cast<int>(sz.returns[0]), 64);
                    for (int i = 0; i < total; ++i) {
                        vise_native_ctx_v1 gi{};
                        gi.arg_count = 2;
                        gi.args[0] = static_cast<uint64_t>(i);
                        gi.args[1] = static_cast<uint64_t>(set_id);
                        if (!safe_invoke(fn_get_indexed_item_, gi, "GET_INDEXED_ITEM_IN_ITEMSET") || gi.return_count < 1) continue;

                        vise_native_ctx_v1 gp{};
                        gp.arg_count = 1;
                        gp.args[0] = gi.returns[0];
                        if (!safe_invoke(fn_ped_from_item_, gp, "_GET_PED_FROM_INDEXED_ITEM") || gp.return_count < 2) continue;

                        inspect_ped(EntityHandle16{gp.returns[0], gp.returns[1]}, false);
                    }
                }
            }

            vise_native_ctx_v1 dset{};
            dset.arg_count = 1;
            dset.args[0] = static_cast<uint64_t>(set_id);
            safe_invoke(fn_destroy_itemset_, dset, "DESTROY_ITEMSET");
        }
    }

    // Fallback multi-ring sampling via PED::GET_CLOSEST_PED if itemset returned none
    if (s.nearby.empty() && fn_closest_ped_) {
        static constexpr float kOffsets[9][2] = {
            {0.0f, 0.0f}, {5.0f, 0.0f}, {-5.0f, 0.0f}, {0.0f, 5.0f}, {0.0f, -5.0f},
            {11.0f, 11.0f}, {-11.0f, 11.0f}, {11.0f, -11.0f}, {-11.0f, -11.0f}
        };
        for (const auto& off : kOffsets) {
            alignas(16) uint64_t out_ped[4]{};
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
            if (safe_invoke(fn_closest_ped_, ctx, "GET_CLOSEST_PED") && ctx.return_count >= 1 && ctx.returns[0] != 0) {
                inspect_ped(EntityHandle16{out_ped[0], out_ped[1]}, false);
            }
        }
    }

    s.target_index = select_and_rank_targets(s.nearby, sticky_target_short_id);

    {
        std::lock_guard<std::mutex> lk(cache_mu_);
        last_nearby_ = s.nearby;
    }
    return s;
}

std::string WorldScanner::build_snapshot_json(const WorldSample& s) const {
    auto npc_json = [](const ScannedNPC& n) {
        char buf[896];
        std::snprintf(buf, sizeof(buf),
            R"({"handle":%u,"signature":"%s","name":"%s","gender":"%s","age_bracket":"%s","occupation":"%s","activity":"%s","distance":%.2f,"cone_dot":%.2f,"x":%.2f,"y":%.2f,"z":%.2f,"in_vehicle":%s,"is_aimed":%s,"is_locked_on":%s})",
            n.handle.short_id(),
            n.signature.c_str(),
            json::escape(n.display_name).c_str(),
            n.gender.c_str(),
            n.age_bracket.c_str(),
            json::escape(n.role_ptbr).c_str(),
            json::escape(n.activity).c_str(),
            n.distance,
            n.cone_dot,
            n.pos.x, n.pos.y, n.pos.z,
            n.in_vehicle ? "true" : "false",
            n.is_aimed ? "true" : "false",
            n.is_locked_on ? "true" : "false");
        return std::string(buf);
    };

    std::string out = "{";
    out += "\"zone\":\"" + json::escape(s.zone) + "\",";
    out += "\"weather\":\"" + json::escape(s.weather) + "\",";
    out += "\"game_time\":\"" + json::escape(s.game_time) + "\",";
    out += "\"protagonist\":\"" + json::escape(s.protagonist) + "\",";
    out += "\"player_weapon\":\"" + json::escape(s.player_weapon) + "\",";
    out += "\"indoors\":" + std::string(s.indoors ? "true" : "false") + ",";
    out += "\"player_in_combat\":" + std::string((s.player_in_combat || s.player_shooting || s.player_melee) ? "true" : "false") + ",";
    out += "\"wanted_level\":" + std::to_string(s.wanted_level) + ",";
    char pbuf[160];
    std::snprintf(pbuf, sizeof(pbuf), "\"player_speed\":%.2f,\"player_x\":%.2f,\"player_y\":%.2f,\"player_z\":%.2f,",
        s.player_speed, s.player_pos.x, s.player_pos.y, s.player_pos.z);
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
