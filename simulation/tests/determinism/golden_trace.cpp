// golden_trace — see golden_trace.h for what is covered and why.

#include "golden_trace.h"

#include <bit>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "modules/persistence/persistence_module.h"

namespace econlife::golden {

namespace {

// ── SHA-256 (FIPS 180-4) ────────────────────────────────────────────────────
// Public-domain reference implementation, transcribed inline so the harness
// has no external crypto dependency. Produces a 32-byte digest.

struct Sha256 {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t buffer[64];
    uint32_t buflen;

    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};

    static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

    void init() {
        state[0] = 0x6a09e667;
        state[1] = 0xbb67ae85;
        state[2] = 0x3c6ef372;
        state[3] = 0xa54ff53a;
        state[4] = 0x510e527f;
        state[5] = 0x9b05688c;
        state[6] = 0x1f83d9ab;
        state[7] = 0x5be0cd19;
        bitlen = 0;
        buflen = 0;
    }

    void transform(const uint8_t block[64]) {
        uint32_t w[64];
        for (uint32_t i = 0; i < 16; ++i) {
            w[i] = (uint32_t(block[i * 4]) << 24) | (uint32_t(block[i * 4 + 1]) << 16) |
                   (uint32_t(block[i * 4 + 2]) << 8) | uint32_t(block[i * 4 + 3]);
        }
        for (uint32_t i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = h + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }

    void update(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            buffer[buflen++] = data[i];
            if (buflen == 64) {
                transform(buffer);
                bitlen += 512;
                buflen = 0;
            }
        }
    }

    void finalize(uint8_t out[32]) {
        uint64_t total_bits = bitlen + uint64_t(buflen) * 8;
        buffer[buflen++] = 0x80;
        if (buflen > 56) {
            while (buflen < 64)
                buffer[buflen++] = 0;
            transform(buffer);
            buflen = 0;
        }
        while (buflen < 56)
            buffer[buflen++] = 0;
        for (int i = 7; i >= 0; --i) {
            buffer[buflen++] = static_cast<uint8_t>((total_bits >> (i * 8)) & 0xFF);
        }
        transform(buffer);
        for (int i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<uint8_t>((state[i] >> 24) & 0xFF);
            out[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xFF);
            out[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xFF);
            out[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFF);
        }
    }
};

constexpr uint32_t Sha256::K[64];

// ── FNV-1a fingerprint ──────────────────────────────────────────────────────
// Floats are hashed by their bit pattern; integers (and bools, enums) are
// widened to 64 bits and hashed as integers, so no integer above 2^24 can
// collide with its neighbour the way it did when it was routed through float.

struct Fnv {
    uint64_t h = 1469598103934665603ULL;
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ULL;
        }
    }
    void f(float v) { bytes(&v, sizeof(v)); }
    void u(uint64_t v) { bytes(&v, sizeof(v)); }
    template <class T>
    void i(T v) {
        u(static_cast<uint64_t>(v));
    }
    void s(const std::string& v) {
        u(v.size());
        if (!v.empty())
            bytes(v.data(), v.size());
    }
};

uint32_t bits(float v) {
    uint32_t b;
    std::memcpy(&b, &v, sizeof(b));
    return b;
}

// One named field of a record. Integers keep their full width.
struct Field {
    const char* name;
    int64_t index;  // element index inside a repeated block, or -1
    bool is_int;
    float f;
    uint64_t u;
};

void put_f(std::vector<Field>& out, const char* name, float v, int64_t index = -1) {
    out.push_back({name, index, false, v, 0});
}

template <class T>
void put_i(std::vector<Field>& out, const char* name, T v, int64_t index = -1) {
    out.push_back({name, index, true, 0.0f, static_cast<uint64_t>(v)});
}

void hash_fields(Fnv& h, const std::vector<Field>& fields) {
    for (const auto& fd : fields) {
        if (fd.is_int)
            h.u(fd.u);
        else
            h.f(fd.f);
    }
}

// Mirrors write_province (persistence_module.cpp) in writer order, minus the
// three build-time constants named in golden_trace.h.
void province_fields(const Province& p, std::vector<Field>& out) {
    out.clear();
    put_i(out, "id", p.id);

    const auto& g = p.geography;
    put_f(out, "geo.latitude", g.latitude);
    put_f(out, "geo.longitude", g.longitude);
    put_f(out, "geo.elevation_avg_m", g.elevation_avg_m);
    put_f(out, "geo.terrain_roughness", g.terrain_roughness);
    put_f(out, "geo.forest_coverage", g.forest_coverage);
    put_f(out, "geo.arable_land_fraction", g.arable_land_fraction);
    put_f(out, "geo.coastal_length_km", g.coastal_length_km);
    put_i(out, "geo.is_landlocked", g.is_landlocked);
    put_f(out, "geo.port_capacity", g.port_capacity);
    put_f(out, "geo.river_access", g.river_access);
    put_f(out, "geo.area_km2", g.area_km2);

    const auto& cl = p.climate;
    put_i(out, "climate.koppen_zone", cl.koppen_zone);
    put_f(out, "climate.temperature_avg_c", cl.temperature_avg_c);
    put_f(out, "climate.temperature_min_c", cl.temperature_min_c);
    put_f(out, "climate.temperature_max_c", cl.temperature_max_c);
    put_f(out, "climate.precipitation_mm", cl.precipitation_mm);
    put_f(out, "climate.precipitation_seasonality", cl.precipitation_seasonality);
    put_f(out, "climate.drought_vulnerability", cl.drought_vulnerability);
    put_f(out, "climate.flood_vulnerability", cl.flood_vulnerability);
    put_f(out, "climate.wildfire_vulnerability", cl.wildfire_vulnerability);
    put_f(out, "climate.climate_stress_current", cl.climate_stress_current);

    put_i(out, "deposits.count", p.deposits.size());
    for (size_t k = 0; k < p.deposits.size(); ++k) {
        const auto& d = p.deposits[k];
        const auto ix = static_cast<int64_t>(k);
        put_i(out, "deposit.id", d.id, ix);
        put_i(out, "deposit.type", d.type, ix);
        put_f(out, "deposit.quantity", static_cast<float>(d.quantity), ix);
        put_f(out, "deposit.quality", d.quality, ix);
        put_f(out, "deposit.depth", d.depth, ix);
        put_f(out, "deposit.accessibility", d.accessibility, ix);
        put_f(out, "deposit.depletion_rate", d.depletion_rate, ix);
        put_f(out, "deposit.quantity_remaining", static_cast<float>(d.quantity_remaining), ix);
        put_i(out, "deposit.era_unlock", d.era_unlock, ix);
        // Legacy amounts are floats exactly, so their traces stay comparable with older
        // ones. Other units add their full bits.
        if (d.unit != StockUnit::Legacy) {
            put_i(out, "deposit.unit", d.unit, ix);
            put_i(out, "deposit.quantity_bits", std::bit_cast<uint64_t>(d.quantity), ix);
            put_i(out, "deposit.quantity_remaining_bits",
                  std::bit_cast<uint64_t>(d.quantity_remaining), ix);
        }
    }

    const auto& dm = p.demographics;
    put_i(out, "demo.total_population", dm.total_population);
    put_f(out, "demo.median_age", dm.median_age);
    put_f(out, "demo.education_level", dm.education_level);
    put_f(out, "demo.income_low_fraction", dm.income_low_fraction);
    put_f(out, "demo.income_middle_fraction", dm.income_middle_fraction);
    put_f(out, "demo.income_high_fraction", dm.income_high_fraction);
    put_f(out, "demo.political_lean", dm.political_lean);

    put_f(out, "infrastructure_rating", p.infrastructure_rating);
    put_f(out, "agricultural_productivity", p.agricultural_productivity);
    put_f(out, "energy_cost_baseline", p.energy_cost_baseline);
    put_f(out, "trade_openness", p.trade_openness);
    put_i(out, "lod_level", p.lod_level);

    const auto& cm = p.community;
    put_f(out, "community.cohesion", cm.cohesion);
    put_f(out, "community.grievance_level", cm.grievance_level);
    put_f(out, "community.institutional_trust", cm.institutional_trust);
    put_f(out, "community.resource_access", cm.resource_access);
    put_i(out, "community.response_stage", cm.response_stage);

    const auto& po = p.political;
    put_i(out, "political.governing_office_id", po.governing_office_id);
    put_f(out, "political.approval_rating", po.approval_rating);
    put_i(out, "political.election_due_tick", po.election_due_tick);
    put_f(out, "political.corruption_index", po.corruption_index);

    const auto& cd = p.conditions;
    put_f(out, "conditions.stability_score", cd.stability_score);
    put_f(out, "conditions.inequality_index", cd.inequality_index);
    put_f(out, "conditions.regulatory_compliance_index", cd.regulatory_compliance_index);
    put_f(out, "conditions.drought_modifier", cd.drought_modifier);
    put_f(out, "conditions.flood_modifier", cd.flood_modifier);

    put_i(out, "significant_npc_ids.count", p.significant_npc_ids.size());
    for (size_t k = 0; k < p.significant_npc_ids.size(); ++k)
        put_i(out, "significant_npc_id", p.significant_npc_ids[k], static_cast<int64_t>(k));

    put_i(out, "cohort.present", p.cohort_stats != nullptr);
    if (const auto* c = p.cohort_stats.get()) {
        put_i(out, "c.total_population", c->total_population);
        put_f(out, "c.median_age", c->median_age);
        put_f(out, "c.working_age_fraction", c->working_age_fraction);
        put_f(out, "c.dependency_ratio", c->dependency_ratio);
        put_f(out, "c.addiction_rate", c->addiction_rate);
        put_f(out, "c.crime_rate", c->crime_rate);
        put_f(out, "c.criminal_dominance_index", c->criminal_dominance_index);
        put_f(out, "c.formal_employment_rate", c->formal_employment_rate);
        put_f(out, "c.sick_rate", c->sick_rate);
        put_f(out, "c.homeless_rate", c->homeless_rate);
        put_f(out, "c.unemployment_rate", c->unemployment_rate);
        put_f(out, "c.subsistence_surplus_ratio", c->subsistence_surplus_ratio);
        put_f(out, "c.hardiness", c->hardiness);
        put_f(out, "c.food_store", c->food_store);
        put_f(out, "c.specialist_fraction", c->specialist_fraction);
        put_f(out, "c.productive_capital", c->productive_capital);
        put_f(out, "c.soil_health", c->soil_health);
        put_f(out, "c.codified_knowledge", c->codified_knowledge);
        put_f(out, "c.plague_susceptible_fraction", c->plague_susceptible_fraction);
        put_f(out, "c.asabiya", c->asabiya);
        put_f(out, "c.wage_reference", c->wage_reference);
        put_f(out, "c.knowledge_level", c->knowledge_level);
        put_f(out, "c.forest_health", c->forest_health);
        put_f(out, "c.topsoil", c->topsoil);
        put_f(out, "c.tech_food_mult", c->tech_food_mult);
        put_f(out, "c.tech_mortality_mult", c->tech_mortality_mult);
        put_f(out, "c.tech_knowledge_mult", c->tech_knowledge_mult);
        put_f(out, "c.nutrition", c->nutrition);
        put_f(out, "c.health", c->health);
        put_f(out, "c.schooling", c->schooling);
        put_f(out, "c.mean_income", c->mean_income);
        put_f(out, "c.gini_coefficient", c->gini_coefficient);
        put_f(out, "c.regional_wage_anchor", c->regional_wage_anchor);
        put_i(out, "c.cohorts.count", c->cohorts.size());
        for (const auto& [group, co] : c->cohorts) {
            const auto ix = static_cast<int64_t>(group);
            // The key is serialized (write_u8(group)) ahead of the values, so it
            // is hashed as a field, not only used as the printed index.
            put_i(out, "cohort.group", group, ix);
            put_i(out, "cohort.size", co.size, ix);
            put_f(out, "cohort.median_income", co.median_income, ix);
            put_f(out, "cohort.education_level", co.education_level, ix);
            put_f(out, "cohort.employment_rate", co.employment_rate, ix);
            put_f(out, "cohort.political_lean", co.political_lean, ix);
            put_f(out, "cohort.grievance_contribution", co.grievance_contribution, ix);
            put_f(out, "cohort.addiction_prevalence", co.addiction_prevalence, ix);
        }
    }

    put_i(out, "has_karst", p.has_karst);
    put_f(out, "historical_trauma_index", p.historical_trauma_index);
    put_i(out, "region_id", p.region_id);
    put_i(out, "nation_id", p.nation_id);

    put_i(out, "links.count", p.links.size());
    for (size_t k = 0; k < p.links.size(); ++k) {
        const auto& l = p.links[k];
        const auto ix = static_cast<int64_t>(k);
        put_i(out, "link.neighbor_h3", l.neighbor_h3, ix);
        put_i(out, "link.type", l.type, ix);
        put_f(out, "link.shared_border_km", l.shared_border_km, ix);
        put_f(out, "link.transit_terrain_cost", l.transit_terrain_cost, ix);
        put_f(out, "link.infrastructure_bonus", l.infrastructure_bonus, ix);
    }

    put_i(out, "market_ids.count", p.market_ids.size());
    for (size_t k = 0; k < p.market_ids.size(); ++k)
        put_i(out, "market_id", p.market_ids[k], static_cast<int64_t>(k));

    const auto& fi = p.fisheries;
    put_i(out, "fish.access_type", fi.access_type);
    put_f(out, "fish.carrying_capacity", fi.carrying_capacity);
    put_f(out, "fish.current_stock", fi.current_stock);
    put_f(out, "fish.max_sustainable_yield", fi.max_sustainable_yield);
    put_f(out, "fish.intrinsic_growth_rate", fi.intrinsic_growth_rate);
    put_f(out, "fish.seasonal_closure", fi.seasonal_closure);
    put_i(out, "fish.is_migratory", fi.is_migratory);
}

// Mirrors write_market: all seven floats.
void market_fields(const RegionalMarket& m, std::vector<Field>& out) {
    out.clear();
    put_i(out, "good_id", m.good_id);
    put_i(out, "province_id", m.province_id);
    put_f(out, "spot", m.spot_price);
    put_f(out, "equilibrium", m.equilibrium_price);
    put_f(out, "adjustment", m.adjustment_rate);
    put_f(out, "supply", m.supply);
    put_f(out, "demand", m.demand_buffer);
    put_f(out, "import_ceiling", m.import_price_ceiling);
    put_f(out, "export_floor", m.export_price_floor);
}

// Mirrors write_business.
void business_fields(const NPCBusiness& b, std::vector<Field>& out) {
    out.clear();
    put_i(out, "id", b.id);
    put_i(out, "sector", b.sector);
    put_i(out, "profile", b.profile);
    put_f(out, "cash", b.cash);
    put_f(out, "revenue_per_tick", b.revenue_per_tick);
    put_f(out, "cost_per_tick", b.cost_per_tick);
    put_f(out, "market_share", b.market_share);
    put_i(out, "strategic_decision_tick", b.strategic_decision_tick);
    put_i(out, "dispatch_day_offset", b.dispatch_day_offset);
    put_f(out, "effective_tech_tier", b.actor_tech_state.effective_tech_tier);
    put_i(out, "criminal_sector", b.criminal_sector);
    put_i(out, "province_id", b.province_id);
    put_f(out, "regulatory_violation_severity", b.regulatory_violation_severity);
    put_i(out, "default_activity_scope", b.default_activity_scope);
    put_i(out, "owner_id", b.owner_id);
    put_f(out, "deferred_salary_liability", b.deferred_salary_liability);
    put_f(out, "accounts_payable_float", b.accounts_payable_float);
}

void hash_knowledge(Fnv& h, const KnowledgeEntry& k) {
    h.i(k.subject_id);
    h.i(k.secondary_subject_id);
    h.i(k.type);
    h.f(k.confidence);
    h.i(k.acquired_at_tick);
    h.i(k.source_npc_id);
    h.i(k.original_scope);
}

// Per-NPC digests: the whole record (mirrors write_npc) and the three
// collections whose CONTENTS, not just sizes, the detail line reports.
struct NpcDigest {
    uint64_t all;
    uint64_t memory;
    uint64_t knowledge;
    uint64_t relationships;
};

NpcDigest npc_digest(const NPC& n) {
    Fnv mem, know, rel;
    mem.u(n.memory_log.size());
    for (const auto& m : n.memory_log) {
        mem.i(m.tick_timestamp);
        mem.i(m.type);
        mem.i(m.subject_id);
        mem.f(m.emotional_weight);
        mem.f(m.decay);
        mem.i(m.is_actionable);
    }
    know.u(n.known_evidence.size());
    for (const auto& k : n.known_evidence)
        hash_knowledge(know, k);
    know.u(n.known_relationships.size());
    for (const auto& k : n.known_relationships)
        hash_knowledge(know, k);
    rel.u(n.relationships.size());
    for (const auto& r : n.relationships) {
        rel.i(r.target_npc_id);
        rel.f(r.trust);
        rel.f(r.fear);
        rel.f(r.obligation_balance);
        rel.u(r.shared_secrets.size());
        for (uint32_t s : r.shared_secrets)
            rel.i(s);
        rel.i(r.last_interaction_tick);
        rel.i(r.is_movement_ally);
        rel.f(r.recovery_ceiling);
    }

    Fnv all;
    all.i(n.id);
    all.i(n.role);
    for (float wt : n.motivations.weights)
        all.f(wt);
    all.f(n.risk_tolerance);
    all.u(mem.h);
    all.u(know.h);
    all.u(rel.h);
    all.f(n.capital);
    all.f(n.social_capital);
    all.u(n.contact_ids.size());
    for (uint32_t c : n.contact_ids)
        all.i(c);
    all.i(n.movement_follower_count);
    all.i(n.home_province_id);
    all.i(n.current_province_id);
    all.i(n.travel_status);
    all.i(n.status);
    const auto& a = n.addiction_state;
    all.i(a.stage);
    all.s(a.substance_key);
    all.f(a.tolerance);
    all.f(a.craving);
    all.i(a.consecutive_use_ticks);
    all.i(a.clean_ticks);
    all.i(a.supply_gap_ticks);
    all.f(a.relapse_probability);
    all.f(a.withdrawal_health);
    all.i(a.terminal_ticks);
    all.f(n.age_years);
    const auto& im = n.investigator_meter;
    all.f(im.current_level);
    all.i(im.status);
    all.i(im.target_npc_id);
    all.i(im.opened_tick);
    all.i(im.case_escalated);
    all.i(n.occupation);
    return {all.h, mem.h, know.h, rel.h};
}

// Mirrors write_nation.
void hash_nation(Fnv& h, const Nation& n) {
    h.i(n.id);
    h.s(n.name);
    h.s(n.currency_code);
    h.i(n.government_type);
    const auto& pc = n.political_cycle;
    h.i(pc.current_administration_tick);
    h.f(pc.national_approval);
    h.i(pc.election_campaign_active);
    h.i(pc.next_election_tick);
    h.f(pc.national_legitimacy);
    h.u(n.province_ids.size());
    for (uint32_t pid : n.province_ids)
        h.i(pid);
    h.f(n.corporate_tax_rate);
    h.f(n.income_tax_rate_top_bracket);
    h.u(n.diplomatic_relations.size());
    for (const auto& [k, v] : n.diplomatic_relations) {
        h.i(k);
        h.f(v);
    }
    h.i(n.lod1_profile.has_value());
    if (n.lod1_profile.has_value()) {
        const auto& lp = *n.lod1_profile;
        h.f(lp.export_margin);
        h.f(lp.import_premium);
        h.f(lp.trade_openness);
        h.f(lp.tech_tier_modifier);
        h.f(lp.population_modifier);
        h.f(lp.research_investment);
        h.i(lp.current_tier);
        h.f(lp.stability_delta_this_month);
        h.f(lp.climate_stress_aggregate);
        h.f(lp.climate_vulnerability);
        h.f(lp.geographic_centroid_lat);
        h.f(lp.geographic_centroid_lon);
        h.f(lp.lod1_transit_variability_multiplier);
        h.s(lp.archetype);
    }
}

void append(std::string& out, const char* buf, int n, size_t cap) {
    if (n <= 0)
        return;
    const auto len = static_cast<size_t>(n);
    out.append(buf, len < cap ? len : cap - 1);
}

}  // namespace

std::string sha256_hex(const std::vector<uint8_t>& bytes) {
    Sha256 ctx;
    ctx.init();
    if (!bytes.empty()) {
        ctx.update(bytes.data(), bytes.size());
    }
    uint8_t digest[32];
    ctx.finalize(digest);

    static const char* hex = "0123456789abcdef";
    std::string out(64, '0');
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = hex[(digest[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[digest[i] & 0xF];
    }
    return out;
}

FamilyFingerprints fingerprint_families(const WorldState& w) {
    Fnv nations, provinces, npcs, markets, businesses;
    for (const auto& n : w.nations)
        hash_nation(nations, n);
    std::vector<Field> fields;
    for (const auto& p : w.provinces) {
        province_fields(p, fields);
        hash_fields(provinces, fields);
    }
    // Both NPC collections persistence writes through write_npc, each preceded by
    // its own tag and count, so moving an NPC between them changes the family.
    npcs.u(0x5349474EULL);  // "SIGN"
    npcs.u(w.significant_npcs.size());
    for (const auto& n : w.significant_npcs)
        npcs.u(npc_digest(n).all);
    npcs.u(0x424B474EULL);  // "BKGN"
    npcs.u(w.named_background_npcs.size());
    for (const auto& n : w.named_background_npcs)
        npcs.u(npc_digest(n).all);
    for (const auto& m : w.regional_markets) {
        market_fields(m, fields);
        hash_fields(markets, fields);
    }
    for (const auto& b : w.npc_businesses) {
        business_fields(b, fields);
        hash_fields(businesses, fields);
    }
    return {nations.h, provinces.h, npcs.h, markets.h, businesses.h};
}

std::string render_trace_tick(const WorldState& w, uint32_t detail_through_tick) {
    std::string out;
    char buf[512];
    const FamilyFingerprints fp = fingerprint_families(w);
    const std::string full = sha256_hex(PersistenceModule::serialize(w));
    int n = std::snprintf(buf, sizeof(buf),
                          "tick %u state=%.16s nations=%016llx provinces=%016llx npcs=%016llx "
                          "markets=%016llx businesses=%016llx\n",
                          w.current_tick, full.c_str(), static_cast<unsigned long long>(fp.nations),
                          static_cast<unsigned long long>(fp.provinces),
                          static_cast<unsigned long long>(fp.npcs),
                          static_cast<unsigned long long>(fp.markets),
                          static_cast<unsigned long long>(fp.businesses));
    append(out, buf, n, sizeof(buf));
    if (w.current_tick > detail_through_tick)
        return out;

    std::vector<Field> fields;
    for (const auto& p : w.provinces) {
        province_fields(p, fields);
        for (const auto& fd : fields) {
            char idx[32] = "";
            if (fd.index >= 0)
                std::snprintf(idx, sizeof(idx), "[%lld]", static_cast<long long>(fd.index));
            if (fd.is_int) {
                n = std::snprintf(buf, sizeof(buf), "  t%u province %u %s%s %llu\n", w.current_tick,
                                  p.id, fd.name, idx, static_cast<unsigned long long>(fd.u));
            } else {
                n = std::snprintf(buf, sizeof(buf), "  t%u province %u %s%s %08x %.9g\n",
                                  w.current_tick, p.id, fd.name, idx, bits(fd.f),
                                  static_cast<double>(fd.f));
            }
            append(out, buf, n, sizeof(buf));
        }
    }
    for (const auto& m : w.regional_markets) {
        n = std::snprintf(buf, sizeof(buf),
                          "  t%u market g%u p%u spot %08x equilibrium %08x adjustment %08x "
                          "supply %08x demand %08x import_ceiling %08x export_floor %08x\n",
                          w.current_tick, m.good_id, m.province_id, bits(m.spot_price),
                          bits(m.equilibrium_price), bits(m.adjustment_rate), bits(m.supply),
                          bits(m.demand_buffer), bits(m.import_price_ceiling),
                          bits(m.export_price_floor));
        append(out, buf, n, sizeof(buf));
    }
    // "npc" = significant_npcs, "bg_npc" = named_background_npcs.
    const std::pair<const char*, const std::vector<NPC>*> npc_sets[] = {
        {"npc", &w.significant_npcs},
        {"bg_npc", &w.named_background_npcs},
    };
    for (const auto& [kind, set] : npc_sets) {
        for (const auto& npc : *set) {
            const NpcDigest d = npc_digest(npc);
            n = std::snprintf(
                buf, sizeof(buf),
                "  t%u %s %u capital %08x social %08x mem %zu/%016llx "
                "know %zu/%016llx rel %zu/%016llx all %016llx\n",
                w.current_tick, kind, npc.id, bits(npc.capital), bits(npc.social_capital),
                npc.memory_log.size(), static_cast<unsigned long long>(d.memory),
                npc.known_evidence.size() + npc.known_relationships.size(),
                static_cast<unsigned long long>(d.knowledge), npc.relationships.size(),
                static_cast<unsigned long long>(d.relationships),
                static_cast<unsigned long long>(d.all));
            append(out, buf, n, sizeof(buf));
        }
    }
    for (const auto& b : w.npc_businesses) {
        business_fields(b, fields);
        Fnv all;
        hash_fields(all, fields);
        n = std::snprintf(buf, sizeof(buf),
                          "  t%u business %u cash %08x revenue %08x cost %08x share %08x "
                          "all %016llx\n",
                          w.current_tick, b.id, bits(b.cash), bits(b.revenue_per_tick),
                          bits(b.cost_per_tick), bits(b.market_share),
                          static_cast<unsigned long long>(all.h));
        append(out, buf, n, sizeof(buf));
    }
    return out;
}

bool write_trace_tick(std::FILE* f, const WorldState& w, uint32_t detail_through_tick) {
    if (f == nullptr)
        return false;
    const std::string text = render_trace_tick(w, detail_through_tick);
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (std::fflush(f) == 0) && ok;
    ok = (std::ferror(f) == 0) && ok;
    return ok;
}

bool close_trace(std::FILE* f) {
    if (f == nullptr)
        return false;
    const bool clean = std::ferror(f) == 0;
    return (std::fclose(f) == 0) && clean;
}

void print_usage(std::FILE* f, const char* prog) {
    std::fprintf(f,
                 "Usage: %s --seed N --ticks N --npcs N --provinces N --out PATH\n"
                 "  --seed N        World seed (default: 42)\n"
                 "  --ticks N       Ticks to simulate (default: 30)\n"
                 "  --npcs N        Significant NPC count (default: 200)\n"
                 "  --provinces N   Province count (default: 4)\n"
                 "  --out PATH      Output file for SHA-256 hex digest (required)\n"
                 "  --trace PATH    Also write per-tick fingerprints (optional; must differ\n"
                 "                  from --out)\n",
                 prog);
}

namespace {

// Parses a whole decimal string into [min, max]. No sign, no whitespace, no
// trailing characters, no overflow: anything else is an argument error, so a
// malformed value can never reach the world factory (where --provinces 0 would
// be a division by zero).
bool parse_uint(const char* name, const char* v, uint64_t min, uint64_t max, uint64_t& result,
                std::string& error) {
    uint64_t acc = 0;
    bool ok = v != nullptr && *v != '\0';
    for (const char* c = v; ok && *c != '\0'; ++c) {
        if (*c < '0' || *c > '9') {
            ok = false;
            break;
        }
        const auto digit = static_cast<uint64_t>(*c - '0');
        if (acc > (max - digit) / 10) {
            ok = false;  // would exceed max (and so can never overflow uint64_t)
            break;
        }
        acc = acc * 10 + digit;
    }
    ok = ok && acc >= min;
    if (!ok) {
        error = std::string("invalid value for ") + name + ": '" + (v ? v : "") +
                "' (expected a decimal integer in [" + std::to_string(min) + ", " +
                std::to_string(max) + "])";
        return false;
    }
    result = acc;
    return true;
}

constexpr uint64_t kU32Max = 0xFFFFFFFFULL;
constexpr uint64_t kU64Max = 0xFFFFFFFFFFFFFFFFULL;

}  // namespace

ParseResult parse_args(int argc, char** argv, Args& out, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0)
            return ParseResult::help;
        if (i + 1 >= argc) {
            error = std::string("missing value for ") + a;
            return ParseResult::error;
        }
        const char* v = argv[++i];
        uint64_t n = 0;
        if (std::strcmp(a, "--seed") == 0) {
            if (!parse_uint(a, v, 0, kU64Max, n, error))
                return ParseResult::error;
            out.seed = n;
        } else if (std::strcmp(a, "--ticks") == 0) {
            if (!parse_uint(a, v, 0, kU32Max, n, error))
                return ParseResult::error;
            out.ticks = static_cast<uint32_t>(n);
        } else if (std::strcmp(a, "--npcs") == 0) {
            if (!parse_uint(a, v, 0, kU32Max, n, error))
                return ParseResult::error;
            out.npcs = static_cast<uint32_t>(n);
        } else if (std::strcmp(a, "--provinces") == 0) {
            // At least one province: NPCs and businesses are assigned i % provinces.
            if (!parse_uint(a, v, 1, kU32Max, n, error))
                return ParseResult::error;
            out.provinces = static_cast<uint32_t>(n);
        } else if (std::strcmp(a, "--trace") == 0) {
            out.trace_path = v;
        } else if (std::strcmp(a, "--out") == 0) {
            out.out_path = v;
        } else {
            error = std::string("unknown argument: ") + a;
            return ParseResult::error;
        }
    }
    if (out.out_path.empty()) {
        error = "--out is required";
        return ParseResult::error;
    }
    if (!out.trace_path.empty()) {
        // Early rejection of the cases that can be decided before anything is
        // created. Aliases that only become resolvable once a file exists (a
        // case-insensitive spelling, a dangling symlink) are caught by
        // open_outputs(), which re-checks identity after creating both files
        // and before a single byte is written to either.
        namespace fs = std::filesystem;
        const fs::path out_p(out.out_path);
        const fs::path trace_p(out.trace_path);
        bool same = out.out_path == out.trace_path ||
                    out_p.lexically_normal() == trace_p.lexically_normal();
        if (!same) {
            std::error_code e1, e2;
            const fs::path a = fs::weakly_canonical(out_p, e1);
            const fs::path b = fs::weakly_canonical(trace_p, e2);
            if (e1 || e2) {
                error = "cannot resolve --out/--trace to check they differ: " +
                        (e1 ? e1 : e2).message();
                return ParseResult::error;
            }
            same = a == b;
        }
        if (!same) {
            // Hard links (and symlinks the canonical form missed) name one file
            // under two paths. Only possible when both already exist; then ask
            // the filesystem. If it cannot answer, refuse rather than risk
            // truncating the trace with the hash.
            std::error_code e_out, e_trace;
            const bool out_exists = fs::exists(out_p, e_out);
            const bool trace_exists = fs::exists(trace_p, e_trace);
            if (e_out || e_trace) {
                error = "cannot check whether --out and --trace are the same file: " +
                        (e_out ? e_out : e_trace).message();
                return ParseResult::error;
            }
            if (out_exists && trace_exists) {
                std::error_code e_eq;
                const bool is_same_file = fs::equivalent(out_p, trace_p, e_eq);
                if (e_eq) {
                    error = "cannot check whether --out and --trace are the same file: " +
                            e_eq.message();
                    return ParseResult::error;
                }
                same = is_same_file;
            }
        }
        if (same) {
            error = "--out and --trace must name different files";
            return ParseResult::error;
        }
    }
    return ParseResult::ok;
}

namespace {

bool truncate_if_regular(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(path), ec))
        return !ec;  // not a regular file (device, pipe): nothing to truncate
    fs::resize_file(fs::path(path), 0, ec);
    return !ec;
}

}  // namespace

// Closes the streams. Never unlinks anything: a user-supplied output path may
// be shared with another invocation, and this utility cannot prove it alone
// created (or exclusively owns) a path.
void abandon_outputs(const Args&, Outputs& outs) {
    if (outs.trace != nullptr) {
        close_trace(outs.trace);
        outs.trace = nullptr;
    }
    if (outs.hash.is_open())
        outs.hash.close();
}

OpenResult open_outputs(const Args& args, Outputs& outs, std::string& error) {
    outs.trace = nullptr;
    namespace fs = std::filesystem;

    if (!args.trace_path.empty()) {
        // "ab": create if missing, never truncate yet. Binary: LF-only everywhere.
        outs.trace = std::fopen(args.trace_path.c_str(), "ab");
        if (outs.trace == nullptr) {
            error = "could not open " + args.trace_path + " for writing";
            return OpenResult::io_error;
        }
    }
    outs.hash.open(args.out_path, std::ios::binary | std::ios::out | std::ios::app);
    if (!outs.hash) {
        error = "could not open " + args.out_path + " for writing";
        abandon_outputs(args, outs);
        return OpenResult::io_error;
    }
    if (outs.trace == nullptr)
        return OpenResult::ok;

    // Both files exist now, so the filesystem can say whether they are one file.
    // Neither has been truncated or written, so rejecting destroys nothing.
    std::error_code ec;
    const bool is_same_file =
        fs::equivalent(fs::path(args.out_path), fs::path(args.trace_path), ec);
    if (ec || is_same_file) {
        error = ec ? "cannot check whether --out and --trace are the same file: " + ec.message()
                   : std::string("--out and --trace must name different files");
        abandon_outputs(args, outs);
        return OpenResult::rejected;
    }
    if (!truncate_if_regular(args.trace_path)) {
        error = "could not truncate " + args.trace_path;
        abandon_outputs(args, outs);
        return OpenResult::io_error;
    }
    return OpenResult::ok;
}

bool write_hash_file(const Args& args, Outputs& outs, const std::string& hex, std::string& error) {
    if (!truncate_if_regular(args.out_path)) {
        error = "could not truncate " + args.out_path;
        return false;
    }
    outs.hash << hex << '\n';
    outs.hash.close();
    if (!outs.hash) {
        error = "write to " + args.out_path + " failed";
        // Best effort: never leave a partial digest that could pass for a
        // published hash. The file is emptied, not removed.
        truncate_if_regular(args.out_path);
        return false;
    }
    return true;
}

}  // namespace econlife::golden
