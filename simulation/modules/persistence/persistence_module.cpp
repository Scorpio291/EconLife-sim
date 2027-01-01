#include "persistence_module.h"

#include <lz4.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "core/world_gen/goods_catalog.h"
#include "core/world_state/apply_deltas.h"  // rebuild_npc_indices
#include "core/world_state/delta_buffer.h"
#include "core/world_state/player.h"
#include "core/world_state/world_state.h"

namespace econlife {

// ── Flat binary serialization helpers ────────────────────────────────────────
// All multi-byte values are little-endian. Floats are stored as raw IEEE 754
// binary via memcpy (zero precision loss per spec invariant 8).

namespace {

class ByteWriter {
   public:
    void write_u8(uint8_t v) { buf_.push_back(v); }

    void write_u32(uint32_t v) {
        buf_.push_back(static_cast<uint8_t>(v & 0xFF));
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buf_.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buf_.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }

    void write_u64(uint64_t v) {
        write_u32(static_cast<uint32_t>(v & 0xFFFFFFFF));
        write_u32(static_cast<uint32_t>((v >> 32) & 0xFFFFFFFF));
    }

    void write_float(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        write_u32(bits);
    }

    void write_double(double v) {
        uint64_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        write_u64(bits);
    }

    void write_bool(bool v) { write_u8(v ? 1 : 0); }

    void write_string(const std::string& s) {
        write_u32(static_cast<uint32_t>(s.size()));
        for (char c : s)
            buf_.push_back(static_cast<uint8_t>(c));
    }

    std::vector<uint8_t>& data() { return buf_; }
    const std::vector<uint8_t>& data() const { return buf_; }

   private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
   public:
    ByteReader(const uint8_t* data, size_t size) : data_(data), size_(size), pos_(0) {}

    bool ok() const { return pos_ <= size_; }

    uint8_t read_u8() {
        if (pos_ + 1 > size_) {
            error_ = true;
            return 0;
        }
        return data_[pos_++];
    }

    uint32_t read_u32() {
        if (pos_ + 4 > size_) {
            error_ = true;
            return 0;
        }
        uint32_t v = static_cast<uint32_t>(data_[pos_]) |
                     (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
                     (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
                     (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
        pos_ += 4;
        return v;
    }

    uint64_t read_u64() {
        uint32_t lo = read_u32();
        uint32_t hi = read_u32();
        return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
    }

    float read_float() {
        uint32_t bits = read_u32();
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    double read_double() {
        uint64_t bits = read_u64();
        double v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    bool read_bool() { return read_u8() != 0; }

    std::string read_string() {
        uint32_t len = read_u32();
        if (pos_ + len > size_) {
            error_ = true;
            return "";
        }
        std::string s(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        return s;
    }

    bool has_error() const { return error_; }
    // For a value that no save may hold.
    void reject() { error_ = true; }

    // Bytes left in the decompressed buffer. Used to reject a declared length
    // that cannot possibly be backed by the data before anything is allocated
    // for it — a length in the save file is untrusted input.
    size_t remaining() const { return pos_ <= size_ ? size_ - pos_ : 0; }

   private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_;
    bool error_ = false;
};

// ── Write helpers for compound types ─────────────────────────────────────────

void write_geography(ByteWriter& w, const GeographyProfile& g) {
    w.write_float(g.latitude);
    w.write_float(g.longitude);
    w.write_float(g.elevation_avg_m);
    w.write_float(g.terrain_roughness);
    w.write_float(g.forest_coverage);
    w.write_float(g.arable_land_fraction);
    w.write_float(g.coastal_length_km);
    w.write_bool(g.is_landlocked);
    w.write_float(g.port_capacity);
    w.write_float(g.river_access);
    w.write_float(g.area_km2);
}

void write_climate(ByteWriter& w, const ClimateProfile& c) {
    w.write_u8(static_cast<uint8_t>(c.koppen_zone));
    w.write_float(c.temperature_avg_c);
    w.write_float(c.temperature_min_c);
    w.write_float(c.temperature_max_c);
    w.write_float(c.precipitation_mm);
    w.write_float(c.precipitation_seasonality);
    w.write_float(c.drought_vulnerability);
    w.write_float(c.flood_vulnerability);
    w.write_float(c.wildfire_vulnerability);
    w.write_float(c.climate_stress_current);
}

void write_demographics(ByteWriter& w, const RegionDemographics& d) {
    w.write_u32(d.total_population);
    w.write_float(d.median_age);
    w.write_float(d.education_level);
    w.write_float(d.income_low_fraction);
    w.write_float(d.income_middle_fraction);
    w.write_float(d.income_high_fraction);
    w.write_float(d.political_lean);
}

void write_community(ByteWriter& w, const CommunityState& c) {
    w.write_float(c.cohesion);
    w.write_float(c.grievance_level);
    w.write_float(c.institutional_trust);
    w.write_float(c.resource_access);
    w.write_u8(c.response_stage);
}

void write_political(ByteWriter& w, const RegionalPoliticalState& p) {
    w.write_u32(p.governing_office_id);
    w.write_float(p.approval_rating);
    w.write_u32(p.election_due_tick);
    w.write_float(p.corruption_index);
}

void write_conditions(ByteWriter& w, const RegionConditions& c) {
    // Schema v5: population-fraction monitors (crime_rate, addiction_rate,
    // criminal_dominance_index, formal_employment_rate) moved to
    // RegionCohortStats. This struct now holds only the non-demographic
    // policy/event scalars.
    w.write_float(c.stability_score);
    w.write_float(c.inequality_index);
    w.write_float(c.regulatory_compliance_index);
    w.write_float(c.drought_modifier);
    w.write_float(c.flood_modifier);
}

void write_province_link(ByteWriter& w, const ProvinceLink& l) {
    w.write_u64(l.neighbor_h3);
    w.write_u8(static_cast<uint8_t>(l.type));
    w.write_float(l.shared_border_km);
    w.write_float(l.transit_terrain_cost);
    w.write_float(l.infrastructure_bonus);
}

void write_resource_deposit(ByteWriter& w, const ResourceDeposit& r) {
    w.write_u32(r.id);
    w.write_u8(static_cast<uint8_t>(r.type));
    // v38: both amounts as doubles, and the unit that they count.
    w.write_double(r.quantity);
    w.write_float(r.quality);
    w.write_float(r.depth);
    w.write_float(r.accessibility);
    w.write_float(r.depletion_rate);
    w.write_double(r.quantity_remaining);
    // v35: the era a deposit becomes workable in. Omitting it meant every
    // deposit loaded back at era_unlock = 1 — the struct default — so a save
    // silently unlocked every late-era resource in the world. Extraction
    // facilities that had been idle started producing on load, and the resumed
    // game's economy parted company with the one that was saved.
    w.write_u8(r.era_unlock);
    w.write_u8(static_cast<uint8_t>(r.unit));
}

void write_memory_entry(ByteWriter& w, const MemoryEntry& m) {
    w.write_u32(m.tick_timestamp);
    w.write_u8(static_cast<uint8_t>(m.type));
    w.write_u32(m.subject_id);
    w.write_float(m.emotional_weight);
    w.write_float(m.decay);
    w.write_bool(m.is_actionable);
}

void write_knowledge_entry(ByteWriter& w, const KnowledgeEntry& k) {
    w.write_u32(k.subject_id);
    w.write_u32(k.secondary_subject_id);
    w.write_u8(static_cast<uint8_t>(k.type));
    w.write_float(k.confidence);
    w.write_u32(k.acquired_at_tick);
    w.write_u32(k.source_npc_id);
    w.write_u8(static_cast<uint8_t>(k.original_scope));
}

void write_relationship(ByteWriter& w, const Relationship& r) {
    w.write_u32(r.target_npc_id);
    w.write_float(r.trust);
    w.write_float(r.fear);
    w.write_float(r.obligation_balance);
    w.write_u32(static_cast<uint32_t>(r.shared_secrets.size()));
    for (uint32_t s : r.shared_secrets)
        w.write_u32(s);
    w.write_u32(r.last_interaction_tick);
    w.write_bool(r.is_movement_ally);
    w.write_float(r.recovery_ceiling);
}

void write_motivation(ByteWriter& w, const MotivationVector& m) {
    for (float wt : m.weights)
        w.write_float(wt);
}

void write_npc(ByteWriter& w, const NPC& npc) {
    w.write_u32(npc.id);
    w.write_u8(static_cast<uint8_t>(npc.role));
    write_motivation(w, npc.motivations);
    w.write_float(npc.risk_tolerance);

    // Memory log
    w.write_u32(static_cast<uint32_t>(npc.memory_log.size()));
    for (const auto& m : npc.memory_log)
        write_memory_entry(w, m);

    // Knowledge
    w.write_u32(static_cast<uint32_t>(npc.known_evidence.size()));
    for (const auto& k : npc.known_evidence)
        write_knowledge_entry(w, k);
    w.write_u32(static_cast<uint32_t>(npc.known_relationships.size()));
    for (const auto& k : npc.known_relationships)
        write_knowledge_entry(w, k);

    // Relationships
    w.write_u32(static_cast<uint32_t>(npc.relationships.size()));
    for (const auto& r : npc.relationships)
        write_relationship(w, r);

    // Resources
    w.write_float(npc.capital);
    w.write_float(npc.social_capital);
    w.write_u32(static_cast<uint32_t>(npc.contact_ids.size()));
    for (uint32_t c : npc.contact_ids)
        w.write_u32(c);

    w.write_u32(npc.movement_follower_count);
    w.write_u32(npc.home_province_id);
    w.write_u32(npc.current_province_id);
    w.write_u8(static_cast<uint8_t>(npc.travel_status));
    w.write_u8(static_cast<uint8_t>(npc.status));

    // Addiction state (schema v4). Empty AddictionState (stage=none,
    // everything else 0/empty) serialises as a fixed-size footer so saves
    // produced from worlds with no addiction system loaded still encode
    // cleanly.
    w.write_u8(static_cast<uint8_t>(npc.addiction_state.stage));
    w.write_string(npc.addiction_state.substance_key);
    w.write_float(npc.addiction_state.tolerance);
    w.write_float(npc.addiction_state.craving);
    w.write_u32(npc.addiction_state.consecutive_use_ticks);
    w.write_u32(npc.addiction_state.clean_ticks);
    w.write_u32(npc.addiction_state.supply_gap_ticks);
    w.write_float(npc.addiction_state.relapse_probability);
    // Schema v15: addiction-local withdrawal_health + terminal_ticks. Always
    // written; read_npc gates the read on schema_ver >= 15 so v4..v14 saves
    // (which lack these) load with the defaults (health 1.0, terminal 0).
    w.write_float(npc.addiction_state.withdrawal_health);
    w.write_u32(npc.addiction_state.terminal_ticks);
    // Schema v16: demographic age (population_aging). Trailing field; read_npc
    // gates on schema_ver >= 16 so older saves load with the default (30).
    w.write_float(npc.age_years);
    // Schema v18: first-class InvestigatorMeter. Trailing fields gated on v18.
    w.write_float(npc.investigator_meter.current_level);
    w.write_u8(static_cast<uint8_t>(npc.investigator_meter.status));
    w.write_u32(npc.investigator_meter.target_npc_id);
    w.write_u32(npc.investigator_meter.opened_tick);
    w.write_bool(npc.investigator_meter.case_escalated);
    // Schema v20: livelihood occupation.
    w.write_u32(static_cast<uint32_t>(npc.occupation));
}

void write_evidence_token(ByteWriter& w, const EvidenceToken& e) {
    w.write_u32(e.id);
    w.write_u8(static_cast<uint8_t>(e.type));
    w.write_u32(e.source_npc_id);
    w.write_u32(e.target_npc_id);
    w.write_float(e.actionability);
    w.write_float(e.decay_rate);
    w.write_u32(e.created_tick);
    w.write_u32(e.province_id);
    w.write_bool(e.is_active);
}

void write_obligation(ByteWriter& w, const ObligationNode& o) {
    w.write_u32(o.id);
    w.write_u32(o.creditor_npc_id);
    w.write_u32(o.debtor_npc_id);
    w.write_u8(static_cast<uint8_t>(o.favor_type));
    w.write_float(o.weight);
    w.write_u32(o.created_tick);
    w.write_bool(o.is_active);
}

void write_market(ByteWriter& w, const RegionalMarket& m) {
    w.write_u32(m.good_id);
    w.write_u32(m.province_id);
    w.write_float(m.spot_price);
    w.write_float(m.equilibrium_price);
    w.write_float(m.adjustment_rate);
    w.write_float(m.supply);
    w.write_float(m.demand_buffer);
    w.write_float(m.import_price_ceiling);
    w.write_float(m.export_price_floor);
}

void write_business(ByteWriter& w, const NPCBusiness& b) {
    w.write_u32(b.id);
    w.write_u8(static_cast<uint8_t>(b.sector));
    w.write_u8(static_cast<uint8_t>(b.profile));
    w.write_float(b.cash);
    w.write_float(b.revenue_per_tick);
    w.write_float(b.cost_per_tick);
    w.write_float(b.market_share);
    w.write_u32(b.strategic_decision_tick);
    w.write_u8(b.dispatch_day_offset);
    w.write_float(b.actor_tech_state.effective_tech_tier);
    w.write_bool(b.criminal_sector);
    w.write_u32(b.province_id);
    w.write_float(b.regulatory_violation_severity);
    w.write_u8(static_cast<uint8_t>(b.default_activity_scope));
    w.write_u32(b.owner_id);
    w.write_float(b.deferred_salary_liability);
    w.write_float(b.accounts_payable_float);
}

void write_province(ByteWriter& w, const Province& p) {
    w.write_u64(p.h3_index);
    w.write_u32(p.id);
    w.write_string(p.fictional_name);
    w.write_string(p.real_world_reference);

    write_geography(w, p.geography);
    write_climate(w, p.climate);

    // Deposits
    w.write_u32(static_cast<uint32_t>(p.deposits.size()));
    for (const auto& d : p.deposits)
        write_resource_deposit(w, d);

    write_demographics(w, p.demographics);
    w.write_float(p.infrastructure_rating);
    w.write_float(p.agricultural_productivity);
    w.write_float(p.energy_cost_baseline);
    w.write_float(p.trade_openness);

    w.write_u8(static_cast<uint8_t>(p.lod_level));
    write_community(w, p.community);
    write_political(w, p.political);
    write_conditions(w, p.conditions);

    // NPC ids
    w.write_u32(static_cast<uint32_t>(p.significant_npc_ids.size()));
    for (uint32_t id : p.significant_npc_ids)
        w.write_u32(id);

    // cohort_stats presence flag + data. Schema v5 added all the
    // population-fraction monitors (migrated from RegionConditions plus
    // sick_rate / homeless_rate / unemployment_rate). The presence flag is
    // retained for backward-compat with the in-memory invariant — production
    // worlds always have cohort_stats populated by world_generator.
    bool has_cohort = (p.cohort_stats != nullptr);
    w.write_bool(has_cohort);
    if (has_cohort) {
        w.write_u32(p.cohort_stats->total_population);
        w.write_float(p.cohort_stats->median_age);
        w.write_float(p.cohort_stats->working_age_fraction);
        w.write_float(p.cohort_stats->dependency_ratio);
        // v5 additions:
        w.write_float(p.cohort_stats->addiction_rate);
        w.write_float(p.cohort_stats->crime_rate);
        w.write_float(p.cohort_stats->criminal_dominance_index);
        w.write_float(p.cohort_stats->formal_employment_rate);
        w.write_float(p.cohort_stats->sick_rate);
        w.write_float(p.cohort_stats->homeless_rate);
        w.write_float(p.cohort_stats->unemployment_rate);
        // v19: commons subsistence food surplus (subsistence module).
        w.write_float(p.cohort_stats->subsistence_surplus_ratio);
        // v23: generational population hardiness.
        w.write_float(p.cohort_stats->hardiness);
        // v24: granary food store (commons food economy).
        w.write_float(p.cohort_stats->food_store);
        // v26: the commons stocks that carry a civilisation — the freed stratum, the
        // capital it has built, the fertility of its land, and its written corpus.
        // All four are real accumulated state; losing them on load would silently
        // reset a society's entire material and intellectual inheritance.
        w.write_float(p.cohort_stats->specialist_fraction);
        w.write_float(p.cohort_stats->productive_capital);
        w.write_float(p.cohort_stats->soil_health);
        w.write_float(p.cohort_stats->codified_knowledge);
        // v27: how much of the population has never met the plague. A real stock — it is
        // what makes plague RECUR rather than blip, and reloading a society into a clean
        // slate would hand it back a first wave its history says it already survived.
        w.write_float(p.cohort_stats->plague_susceptible_fraction);
        // v28: asabiya — what a people can do together, forged at frontiers and decaying
        // in the interior. A slow stock with its own century-scale history; reloading a
        // world without it would hand every polity the same starting solidarity.
        w.write_float(p.cohort_stats->asabiya);
        // v29: what people here are USED TO eating. A generation-scale average, and the
        // thing immiseration is measured against — reloading a world without it would
        // hand every society the expectations of a people that had never known better.
        w.write_float(p.cohort_stats->wage_reference);
        // v30: WHAT THIS PLACE KNOWS. Knowledge is held per province now, and the world's
        // figure is the frontier over them; losing the local stocks on load would give
        // every region the leader's learning and erase every regional dark age.
        w.write_float(p.cohort_stats->knowledge_level);
        // v31: the standing wild biomass and the soil profile under it. Real stocks
        // with a centuries-long history: reloading a world without it would hand a
        // civilisation back the forests it had already cut and the herds it had hunted
        // out, and with them a carrying ceiling it no longer had.
        w.write_float(p.cohort_stats->forest_health);
        w.write_float(p.cohort_stats->topsoil);
        // v32: what a province can actually DO. These carry generational inertia now, so
        // they are accumulated state rather than a value recomputed from scratch each
        // tick; reloading without them would hand a society back technique it had lost.
        w.write_float(p.cohort_stats->tech_food_mult);
        w.write_float(p.cohort_stats->tech_mortality_mult);
        w.write_float(p.cohort_stats->tech_knowledge_mult);
        // v33: WHAT THESE PEOPLE ARE. Nutrition is set in childhood and takes a generation
        // to move, schooling three; reloading a world without them would hand a society
        // back the stature and the literacy it had lost, which is the whole point of them.
        w.write_float(p.cohort_stats->nutrition);
        w.write_float(p.cohort_stats->health);
        w.write_float(p.cohort_stats->schooling);
        // v16: background-population cohorts + derived aggregates
        // (population_aging). Read gated on schema_ver >= 16.
        w.write_float(p.cohort_stats->mean_income);
        w.write_float(p.cohort_stats->gini_coefficient);
        w.write_float(p.cohort_stats->regional_wage_anchor);
        w.write_u32(static_cast<uint32_t>(p.cohort_stats->cohorts.size()));
        for (const auto& [group, c] : p.cohort_stats->cohorts) {
            w.write_u8(static_cast<uint8_t>(group));
            w.write_u32(c.size);
            w.write_float(c.median_income);
            w.write_float(c.education_level);
            w.write_float(c.employment_rate);
            w.write_float(c.political_lean);
            w.write_float(c.grievance_contribution);
            w.write_float(c.addiction_prevalence);
        }
    }

    w.write_bool(p.has_karst);
    w.write_float(p.historical_trauma_index);
    w.write_u32(p.region_id);
    w.write_u32(p.nation_id);

    // Links
    w.write_u32(static_cast<uint32_t>(p.links.size()));
    for (const auto& l : p.links)
        write_province_link(w, l);

    // Market ids
    w.write_u32(static_cast<uint32_t>(p.market_ids.size()));
    for (uint32_t mid : p.market_ids)
        w.write_u32(mid);

    // v25: the full FisheriesProfile. access_type and carrying_capacity are
    // load-bearing, not just current_stock: seasonal_agriculture's
    // process_fisheries early-returns on NoAccess or K <= 0, so a province that
    // loaded with the struct's defaults could never grow or land a stock again —
    // a coastal province became permanently landlocked, and subsistence lost its
    // fisheries natural-capital term. Trailing block; read gated on v25.
    w.write_u8(static_cast<uint8_t>(p.fisheries.access_type));
    w.write_float(p.fisheries.carrying_capacity);
    w.write_float(p.fisheries.current_stock);
    w.write_float(p.fisheries.max_sustainable_yield);
    w.write_float(p.fisheries.intrinsic_growth_rate);
    w.write_float(p.fisheries.seasonal_closure);
    w.write_bool(p.fisheries.is_migratory);
}

void write_nation_political(ByteWriter& w, const NationPoliticalCycleState& p) {
    w.write_u32(p.current_administration_tick);
    w.write_float(p.national_approval);
    w.write_bool(p.election_campaign_active);
    w.write_u32(p.next_election_tick);
    // v25: national_legitimacy. political_cycle folds the provincial target into
    // the previous value as an EMA (alpha 0.05), so the field is its own input
    // every tick — cross-tick state, not a per-tick derivation. Trailing field;
    // read gated on v25 so v24 saves load the 0.5 default.
    w.write_float(p.national_legitimacy);
}

void write_nation(ByteWriter& w, const Nation& n) {
    w.write_u32(n.id);
    w.write_string(n.name);
    w.write_string(n.currency_code);
    w.write_u8(static_cast<uint8_t>(n.government_type));
    write_nation_political(w, n.political_cycle);

    w.write_u32(static_cast<uint32_t>(n.province_ids.size()));
    for (uint32_t pid : n.province_ids)
        w.write_u32(pid);

    w.write_float(n.corporate_tax_rate);
    w.write_float(n.income_tax_rate_top_bracket);

    // diplomatic_relations (sorted by key for determinism)
    w.write_u32(static_cast<uint32_t>(n.diplomatic_relations.size()));
    for (const auto& [k, v] : n.diplomatic_relations) {
        w.write_u32(k);
        w.write_float(v);
    }

    // tariff_schedule pointer — skip (indexed separately in tariff_schedules)
    // lod1_profile
    w.write_bool(n.lod1_profile.has_value());
    if (n.lod1_profile.has_value()) {
        const auto& lp = *n.lod1_profile;
        w.write_float(lp.export_margin);
        w.write_float(lp.import_premium);
        w.write_float(lp.trade_openness);
        w.write_float(lp.tech_tier_modifier);
        w.write_float(lp.population_modifier);
        w.write_float(lp.research_investment);
        w.write_u8(lp.current_tier);
        w.write_float(lp.stability_delta_this_month);
        w.write_float(lp.climate_stress_aggregate);
        w.write_float(lp.climate_vulnerability);
        w.write_float(lp.geographic_centroid_lat);
        w.write_float(lp.geographic_centroid_lon);
        w.write_float(lp.lod1_transit_variability_multiplier);
        w.write_string(lp.archetype);
    }
}

void write_calendar_entry(ByteWriter& w, const CalendarEntry& e) {
    w.write_u32(e.id);
    w.write_u32(e.start_tick);
    w.write_u32(e.duration_ticks);
    w.write_u8(static_cast<uint8_t>(e.type));
    w.write_u32(e.npc_id);
    w.write_bool(e.player_committed);
    w.write_bool(e.mandatory);
    // deadline_consequence
    w.write_float(e.deadline_consequence.relationship_penalty);
    w.write_bool(e.deadline_consequence.npc_initiative);
    w.write_u8(static_cast<uint8_t>(e.deadline_consequence.consequence_type));
    w.write_float(e.deadline_consequence.consequence_severity);
    w.write_u32(e.deadline_consequence.consequence_delay_ticks);
    w.write_string(e.deadline_consequence.default_outcome_description);
    w.write_u32(e.scene_card_id);
}

void write_dialogue_line(ByteWriter& w, const DialogueLine& d) {
    w.write_u32(d.speaker_npc_id);
    w.write_string(d.text);
    w.write_float(d.emotional_tone);
}

void write_player_choice(ByteWriter& w, const PlayerChoice& c) {
    w.write_u32(c.id);
    w.write_string(c.label);
    w.write_string(c.description);
    w.write_u32(c.consequence_id);
}

void write_scene_card(ByteWriter& w, const SceneCard& s) {
    w.write_u32(s.id);
    w.write_u8(static_cast<uint8_t>(s.type));
    w.write_u8(static_cast<uint8_t>(s.setting));
    w.write_u32(s.npc_id);
    w.write_u32(static_cast<uint32_t>(s.dialogue.size()));
    for (const auto& d : s.dialogue)
        write_dialogue_line(w, d);
    w.write_u32(static_cast<uint32_t>(s.choices.size()));
    for (const auto& c : s.choices)
        write_player_choice(w, c);
    w.write_float(s.npc_presentation_state);
    w.write_bool(s.is_authored);
    w.write_u32(s.chosen_choice_id);
    // v34: card lifecycle (class, timing, default outcome).
    w.write_u8(static_cast<uint8_t>(s.card_class));
    w.write_u32(s.created_tick);
    w.write_u32(s.expires_tick);
    w.write_u32(s.default_choice_id);
    w.write_u32(s.resolved_tick);
}

void write_player(ByteWriter& w, const PlayerCharacter& p) {
    w.write_u32(p.id);
    w.write_u8(static_cast<uint8_t>(p.background));
    for (auto t : p.traits)
        w.write_u8(static_cast<uint8_t>(t));
    w.write_u32(p.starting_province_id);

    // Health
    w.write_float(p.health.current_health);
    w.write_float(p.health.lifespan_projection);
    w.write_float(p.health.base_lifespan);
    w.write_float(p.health.exhaustion_accumulator);
    w.write_float(p.health.degradation_rate);

    w.write_float(p.age);

    // Reputation
    w.write_float(p.reputation.public_business);
    w.write_float(p.reputation.public_political);
    w.write_float(p.reputation.public_social);
    w.write_float(p.reputation.street);

    w.write_float(p.wealth);
    w.write_float(p.net_assets);

    // Skills
    w.write_u32(static_cast<uint32_t>(p.skills.size()));
    for (const auto& s : p.skills) {
        w.write_u8(static_cast<uint8_t>(s.domain));
        w.write_float(s.level);
        w.write_float(s.decay_rate);
        w.write_u32(s.last_exercise_tick);
    }

    // Evidence awareness
    w.write_u32(static_cast<uint32_t>(p.evidence_awareness_map.size()));
    for (const auto& e : p.evidence_awareness_map) {
        w.write_u32(e.token_id);
        w.write_u32(e.discovery_tick);
        w.write_u32(e.source_npc_id);
    }

    // Obligation node ids
    w.write_u32(static_cast<uint32_t>(p.obligation_node_ids.size()));
    for (uint32_t id : p.obligation_node_ids)
        w.write_u32(id);

    // Calendar entry ids
    w.write_u32(static_cast<uint32_t>(p.calendar_entry_ids.size()));
    for (uint32_t id : p.calendar_entry_ids)
        w.write_u32(id);

    // Personal
    w.write_u32(p.residence_id);
    w.write_u32(p.partner_npc_id);
    w.write_u32(static_cast<uint32_t>(p.children_npc_ids.size()));
    for (uint32_t id : p.children_npc_ids)
        w.write_u32(id);
    w.write_u32(p.designated_heir_npc_id);

    // Relationships
    w.write_u32(static_cast<uint32_t>(p.relationships.size()));
    for (const auto& r : p.relationships)
        write_relationship(w, r);

    // Network health
    w.write_float(p.network_health.overall_score);
    w.write_float(p.network_health.network_reach);
    w.write_float(p.network_health.network_density);
    w.write_float(p.network_health.vulnerability);
    w.write_u32(p.movement_follower_count);

    // Milestones
    w.write_u32(static_cast<uint32_t>(p.milestone_log.size()));
    for (const auto& m : p.milestone_log) {
        w.write_u8(static_cast<uint8_t>(m.type));
        w.write_u32(m.achieved_tick);
        w.write_string(m.context_summary);
    }

    // Location
    w.write_u32(p.home_province_id);
    w.write_u32(p.current_province_id);
    w.write_u8(static_cast<uint8_t>(p.travel_status));

    // Restoration history
    w.write_u32(p.restoration_history.restoration_count);
    w.write_u32(static_cast<uint32_t>(p.restoration_history.records.size()));
    for (const auto& r : p.restoration_history.records) {
        w.write_u32(r.restoration_index);
        w.write_u32(r.restored_to_tick);
        w.write_u32(r.restoration_real_tick);
        w.write_u32(r.ticks_erased);
        w.write_u8(r.tier_applied);
    }

    // Calendar capacity modifiers
    w.write_u32(static_cast<uint32_t>(p.calendar_capacity_modifiers.size()));
    for (const auto& m : p.calendar_capacity_modifiers) {
        w.write_float(m.delta);
        w.write_u32(m.expires_tick);
        w.write_u8(static_cast<uint8_t>(m.source));
    }

    w.write_bool(p.ironman_eligible);
}

void write_deferred_work_queue(ByteWriter& w, DeferredWorkQueue queue_copy) {
    // Extract all items from queue (copy is intentional)
    std::vector<DeferredWorkItem> items;
    while (!queue_copy.empty()) {
        items.push_back(queue_copy.top());
        queue_copy.pop();
    }
    // Sort by (due_tick, type, subject_id, payload) for determinism — the same
    // total order DeferredWorkComparator drains in, so a queue rebuilt from a
    // save pops its work in exactly the sequence the live one would have.
    std::sort(items.begin(), items.end(), [](const DeferredWorkItem& a, const DeferredWorkItem& b) {
        if (a.due_tick != b.due_tick)
            return a.due_tick < b.due_tick;
        if (a.type != b.type)
            return static_cast<uint8_t>(a.type) < static_cast<uint8_t>(b.type);
        if (a.subject_id != b.subject_id)
            return a.subject_id < b.subject_id;
        return deferred_payload_key(a.payload) < deferred_payload_key(b.payload);
    });

    w.write_u32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.write_u32(item.due_tick);
        w.write_u8(static_cast<uint8_t>(item.type));
        w.write_u32(item.subject_id);
        // Payload variant index + fields
        w.write_u8(static_cast<uint8_t>(item.payload.index()));
        std::visit(
            [&w](const auto& p) {
                using T = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<T, EmptyPayload>) {
                    // nothing
                } else if constexpr (std::is_same_v<T, ConsequencePayload>) {
                    w.write_u32(p.consequence_id);
                } else if constexpr (std::is_same_v<T, TransitPayload>) {
                    w.write_u32(p.shipment_id);
                    w.write_u32(p.destination_province_id);
                } else if constexpr (std::is_same_v<T, NPCRelationshipDecayPayload>) {
                    w.write_u32(p.npc_id);
                } else if constexpr (std::is_same_v<T, EvidenceDecayPayload>) {
                    w.write_u32(p.evidence_token_id);
                } else if constexpr (std::is_same_v<T, NPCBusinessDecisionPayload>) {
                    w.write_u32(p.business_id);
                } else if constexpr (std::is_same_v<T, MarketRecomputePayload>) {
                    w.write_u32(p.good_id);
                    w.write_u32(p.region_id);
                } else if constexpr (std::is_same_v<T, InvestigatorMeterPayload>) {
                    w.write_u32(p.npc_id);
                } else if constexpr (std::is_same_v<T, MaturationPayload>) {
                    w.write_u32(p.business_id);
                    w.write_u32(p.node_key);
                } else if constexpr (std::is_same_v<T, CommercializePayload>) {
                    w.write_u32(p.business_id);
                    w.write_u32(p.node_key);
                    w.write_u8(p.decision);
                } else if constexpr (std::is_same_v<T, PlayerTravelPayload>) {
                    // Variant index 10. Neither this branch nor its reader case
                    // existed: a player in transit when the game was saved
                    // arrived at province 0 on load, because the payload
                    // carrying their destination was written as nothing and
                    // read back as EmptyPayload.
                    w.write_u32(p.destination_province_id);
                }
            },
            item.payload);
    }
}

void write_tariff_schedule(ByteWriter& w, const TariffSchedule& ts) {
    w.write_u32(ts.nation_id);
    w.write_u32(static_cast<uint32_t>(ts.good_tariff_rates.size()));
    for (const auto& [k, v] : ts.good_tariff_rates) {
        w.write_u32(k);
        w.write_float(v);
    }
    w.write_float(ts.default_tariff_rate);
    w.write_u32(static_cast<uint32_t>(ts.trade_agreements.size()));
    for (const auto& ta : ts.trade_agreements) {
        w.write_u32(ta.partner_nation_id);
        w.write_float(ta.tariff_reduction);
        w.write_u32(ta.signed_tick);
        w.write_u32(ta.expires_tick);
        w.write_bool(ta.is_active);
    }
}

void write_good_offer(ByteWriter& w, const GoodOffer& g) {
    w.write_u32(g.good_id);
    w.write_float(g.quantity_available);
    w.write_float(g.offer_price);
}

void write_trade_offer(ByteWriter& w, const NationalTradeOffer& o) {
    w.write_u32(o.nation_id);
    w.write_u32(o.tick_generated);
    w.write_u32(static_cast<uint32_t>(o.exports.size()));
    for (const auto& e : o.exports)
        write_good_offer(w, e);
    w.write_u32(static_cast<uint32_t>(o.imports.size()));
    for (const auto& i : o.imports)
        write_good_offer(w, i);
}

void write_lod1_stats(ByteWriter& w, const std::map<uint32_t, Lod1NationStats>& stats) {
    w.write_u32(static_cast<uint32_t>(stats.size()));
    for (const auto& [nation_id, ns] : stats) {
        w.write_u32(nation_id);
        w.write_u32(static_cast<uint32_t>(ns.production_by_good.size()));
        for (const auto& [k, v] : ns.production_by_good) {
            w.write_u32(k);
            w.write_float(v);
        }
        w.write_u32(static_cast<uint32_t>(ns.consumption_by_good.size()));
        for (const auto& [k, v] : ns.consumption_by_good) {
            w.write_u32(k);
            w.write_float(v);
        }
    }
}

// Schema v6: currencies, facilities, and core GlobalTechnologyState fields.
void write_currency_record(ByteWriter& w, const CurrencyRecord& c) {
    w.write_u32(c.nation_id);
    w.write_string(c.iso_code);
    w.write_float(c.usd_rate);
    w.write_float(c.usd_rate_baseline);
    w.write_float(c.volatility);
    w.write_float(c.foreign_reserves);
    w.write_bool(c.pegged);
    w.write_float(c.peg_rate);
}

CurrencyRecord read_currency_record(ByteReader& r) {
    CurrencyRecord c{};
    c.nation_id = r.read_u32();
    c.iso_code = r.read_string();
    c.usd_rate = r.read_float();
    c.usd_rate_baseline = r.read_float();
    c.volatility = r.read_float();
    c.foreign_reserves = r.read_float();
    c.pegged = r.read_bool();
    c.peg_rate = r.read_float();
    return c;
}

void write_facility(ByteWriter& w, const Facility& f) {
    w.write_u32(f.id);
    w.write_u32(f.business_id);
    w.write_u32(f.province_id);
    w.write_string(f.recipe_id);
    w.write_u32(f.tech_tier);
    w.write_float(f.output_rate_modifier);
    w.write_float(f.soil_health);
    w.write_u32(f.worker_count);
    w.write_bool(f.is_operational);
    // v14 (Phase 11): property_id link. Always written by current code.
    w.write_u32(f.property_id);
    // v36: the plant's physical worker capacity.
    w.write_u32(f.max_workers);
}

Facility read_facility(ByteReader& r, uint32_t schema_ver) {
    Facility f{};
    f.id = r.read_u32();
    f.business_id = r.read_u32();
    f.province_id = r.read_u32();
    f.recipe_id = r.read_string();
    f.tech_tier = r.read_u32();
    f.output_rate_modifier = r.read_float();
    f.soil_health = r.read_float();
    f.worker_count = r.read_u32();
    f.is_operational = r.read_bool();
    // v14 (Phase 11): property_id link. Pre-v14 facility blocks omit it.
    f.property_id = (schema_ver >= 14u) ? r.read_u32() : 0u;
    f.max_workers = (schema_ver >= 36u) ? r.read_u32() : 0u;
    return f;
}

void write_research_project(ByteWriter& w, const ResearchProject& p) {
    w.write_string(p.project_key);
    w.write_u32(p.business_id);
    w.write_u32(p.facility_id);
    w.write_string(p.domain);
    w.write_string(p.target_node_key);
    w.write_float(p.difficulty);
    w.write_float(p.progress);
    w.write_u32(p.researchers_assigned);
    w.write_float(p.funding_per_tick);
    w.write_float(p.success_probability);
    w.write_u32(p.started_tick);
    w.write_bool(p.is_secret);
}

ResearchProject read_research_project(ByteReader& r) {
    ResearchProject p{};
    p.project_key = r.read_string();
    p.business_id = r.read_u32();
    p.facility_id = r.read_u32();
    p.domain = r.read_string();
    p.target_node_key = r.read_string();
    p.difficulty = r.read_float();
    p.progress = r.read_float();
    p.researchers_assigned = r.read_u32();
    p.funding_per_tick = r.read_float();
    p.success_probability = r.read_float();
    p.started_tick = r.read_u32();
    p.is_secret = r.read_bool();
    return p;
}

void write_maturation_project(ByteWriter& w, const MaturationProject& p) {
    w.write_string(p.node_key);
    w.write_u32(p.business_id);
    w.write_u32(p.facility_id);
    w.write_u32(p.researchers_assigned);
    w.write_float(p.funding_per_tick);
    w.write_float(p.progress);
}

MaturationProject read_maturation_project(ByteReader& r) {
    MaturationProject p{};
    p.node_key = r.read_string();
    p.business_id = r.read_u32();
    p.facility_id = r.read_u32();
    p.researchers_assigned = r.read_u32();
    p.funding_per_tick = r.read_float();
    p.progress = r.read_float();
    return p;
}

// Writes the runtime-mutable subset of GlobalTechnologyState. era_triggers
// is config-loaded reference data and not persisted; the engine reloads it
// from packages/base_game/config/rnd_config.json on startup.
void write_global_technology_state(ByteWriter& w, const GlobalTechnologyState& g) {
    w.write_u8(g.current_era);
    w.write_u32(g.era_started_tick);
    for (uint8_t i = 0; i < RESEARCH_DOMAIN_COUNT; ++i)
        w.write_float(g.domain_knowledge[i]);
    w.write_u32(static_cast<uint32_t>(g.active_research_projects.size()));
    for (const auto& p : g.active_research_projects)
        write_research_project(w, p);
    w.write_u32(static_cast<uint32_t>(g.active_maturation_projects.size()));
    for (const auto& p : g.active_maturation_projects)
        write_maturation_project(w, p);
    // v21: accumulated practical knowledge (knowledge module).
    w.write_float(g.knowledge_level);
}

void read_global_technology_state(ByteReader& r, GlobalTechnologyState& g, uint32_t schema_ver) {
    g.current_era = r.read_u8();
    g.era_started_tick = r.read_u32();
    for (uint8_t i = 0; i < RESEARCH_DOMAIN_COUNT; ++i)
        g.domain_knowledge[i] = r.read_float();
    uint32_t rp_count = r.read_u32();
    g.active_research_projects.clear();
    g.active_research_projects.reserve(rp_count);
    for (uint32_t i = 0; i < rp_count; ++i)
        g.active_research_projects.push_back(read_research_project(r));
    uint32_t mp_count = r.read_u32();
    g.active_maturation_projects.clear();
    g.active_maturation_projects.reserve(mp_count);
    for (uint32_t i = 0; i < mp_count; ++i)
        g.active_maturation_projects.push_back(read_maturation_project(r));
    // v21: accumulated practical knowledge. Older saves default to 0.
    if (schema_ver >= 21u)
        g.knowledge_level = r.read_float();
}

void write_route_table(
    ByteWriter& w,
    const std::map<std::pair<uint32_t, uint32_t>, std::array<RouteProfile, 5>>& table) {
    w.write_u32(static_cast<uint32_t>(table.size()));
    for (const auto& [key, routes] : table) {
        w.write_u32(key.first);
        w.write_u32(key.second);
        for (const auto& rp : routes) {
            w.write_float(rp.distance_km);
            w.write_float(rp.route_terrain_roughness);
            w.write_float(rp.min_infrastructure);
            w.write_u8(rp.hop_count);
            w.write_bool(rp.requires_sea_leg);
            w.write_bool(rp.requires_rail);
            w.write_float(rp.concealment_bonus);
            w.write_u32(static_cast<uint32_t>(rp.province_path.size()));
            for (uint32_t p : rp.province_path)
                w.write_u32(p);
        }
    }
}

// ── Read helpers for compound types ──────────────────────────────────────────

GeographyProfile read_geography(ByteReader& r) {
    GeographyProfile g{};
    g.latitude = r.read_float();
    g.longitude = r.read_float();
    g.elevation_avg_m = r.read_float();
    g.terrain_roughness = r.read_float();
    g.forest_coverage = r.read_float();
    g.arable_land_fraction = r.read_float();
    g.coastal_length_km = r.read_float();
    g.is_landlocked = r.read_bool();
    g.port_capacity = r.read_float();
    g.river_access = r.read_float();
    g.area_km2 = r.read_float();
    return g;
}

ClimateProfile read_climate(ByteReader& r) {
    ClimateProfile c{};
    c.koppen_zone = static_cast<KoppenZone>(r.read_u8());
    c.temperature_avg_c = r.read_float();
    c.temperature_min_c = r.read_float();
    c.temperature_max_c = r.read_float();
    c.precipitation_mm = r.read_float();
    c.precipitation_seasonality = r.read_float();
    c.drought_vulnerability = r.read_float();
    c.flood_vulnerability = r.read_float();
    c.wildfire_vulnerability = r.read_float();
    c.climate_stress_current = r.read_float();
    return c;
}

RegionDemographics read_demographics(ByteReader& r) {
    RegionDemographics d{};
    d.total_population = r.read_u32();
    d.median_age = r.read_float();
    d.education_level = r.read_float();
    d.income_low_fraction = r.read_float();
    d.income_middle_fraction = r.read_float();
    d.income_high_fraction = r.read_float();
    d.political_lean = r.read_float();
    return d;
}

CommunityState read_community(ByteReader& r) {
    CommunityState c{};
    c.cohesion = r.read_float();
    c.grievance_level = r.read_float();
    c.institutional_trust = r.read_float();
    c.resource_access = r.read_float();
    c.response_stage = r.read_u8();
    return c;
}

RegionalPoliticalState read_political(ByteReader& r) {
    RegionalPoliticalState p{};
    p.governing_office_id = r.read_u32();
    p.approval_rating = r.read_float();
    p.election_due_tick = r.read_u32();
    p.corruption_index = r.read_float();
    return p;
}

RegionConditions read_conditions(ByteReader& r) {
    RegionConditions c{};
    c.stability_score = r.read_float();
    c.inequality_index = r.read_float();
    c.regulatory_compliance_index = r.read_float();
    c.drought_modifier = r.read_float();
    c.flood_modifier = r.read_float();
    return c;
}

ProvinceLink read_province_link(ByteReader& r) {
    ProvinceLink l{};
    l.neighbor_h3 = r.read_u64();
    l.type = static_cast<LinkType>(r.read_u8());
    l.shared_border_km = r.read_float();
    l.transit_terrain_cost = r.read_float();
    l.infrastructure_bonus = r.read_float();
    return l;
}

ResourceDeposit read_resource_deposit(ByteReader& r, uint32_t schema_ver) {
    ResourceDeposit rd{};
    rd.id = r.read_u32();
    rd.type = static_cast<ResourceType>(r.read_u8());
    const auto amount = [&] {
        return schema_ver >= 38 ? r.read_double() : static_cast<double>(r.read_float());
    };
    rd.quantity = amount();
    rd.quality = r.read_float();
    rd.depth = r.read_float();
    rd.accessibility = r.read_float();
    rd.depletion_rate = r.read_float();
    rd.quantity_remaining = amount();
    if (schema_ver >= 35)
        rd.era_unlock = r.read_u8();
    // Pre-v35 saves keep the struct default of 1. That is the same (wrong)
    // reading they had while running, so an old save behaves as it always did
    // rather than changing under the player.
    if (schema_ver >= 38) {
        const uint8_t unit = r.read_u8();
        if (unit > static_cast<uint8_t>(StockUnit::Tonnes))
            r.reject();
        else
            rd.unit = static_cast<StockUnit>(unit);
    }
    // Before v38 every deposit was in the old units.
    return rd;
}

MemoryEntry read_memory_entry(ByteReader& r) {
    MemoryEntry m{};
    m.tick_timestamp = r.read_u32();
    m.type = static_cast<MemoryType>(r.read_u8());
    m.subject_id = r.read_u32();
    m.emotional_weight = r.read_float();
    m.decay = r.read_float();
    m.is_actionable = r.read_bool();
    return m;
}

KnowledgeEntry read_knowledge_entry(ByteReader& r) {
    KnowledgeEntry k{};
    k.subject_id = r.read_u32();
    k.secondary_subject_id = r.read_u32();
    k.type = static_cast<KnowledgeType>(r.read_u8());
    k.confidence = r.read_float();
    k.acquired_at_tick = r.read_u32();
    k.source_npc_id = r.read_u32();
    k.original_scope = static_cast<VisibilityScope>(r.read_u8());
    return k;
}

Relationship read_relationship(ByteReader& r) {
    Relationship rel{};
    rel.target_npc_id = r.read_u32();
    rel.trust = r.read_float();
    rel.fear = r.read_float();
    rel.obligation_balance = r.read_float();
    uint32_t secrets_count = r.read_u32();
    rel.shared_secrets.resize(secrets_count);
    for (uint32_t i = 0; i < secrets_count; ++i)
        rel.shared_secrets[i] = r.read_u32();
    rel.last_interaction_tick = r.read_u32();
    rel.is_movement_ally = r.read_bool();
    rel.recovery_ceiling = r.read_float();
    return rel;
}

MotivationVector read_motivation(ByteReader& r) {
    MotivationVector m{};
    for (float& w : m.weights)
        w = r.read_float();
    return m;
}

NPC read_npc(ByteReader& r, uint32_t schema_ver) {
    NPC npc{};
    npc.id = r.read_u32();
    npc.role = static_cast<NPCRole>(r.read_u8());
    npc.motivations = read_motivation(r);
    npc.risk_tolerance = r.read_float();

    uint32_t mem_count = r.read_u32();
    npc.memory_log.resize(mem_count);
    for (uint32_t i = 0; i < mem_count; ++i)
        npc.memory_log[i] = read_memory_entry(r);

    uint32_t ke_count = r.read_u32();
    npc.known_evidence.resize(ke_count);
    for (uint32_t i = 0; i < ke_count; ++i)
        npc.known_evidence[i] = read_knowledge_entry(r);

    uint32_t kr_count = r.read_u32();
    npc.known_relationships.resize(kr_count);
    for (uint32_t i = 0; i < kr_count; ++i)
        npc.known_relationships[i] = read_knowledge_entry(r);

    uint32_t rel_count = r.read_u32();
    npc.relationships.resize(rel_count);
    for (uint32_t i = 0; i < rel_count; ++i)
        npc.relationships[i] = read_relationship(r);

    npc.capital = r.read_float();
    npc.social_capital = r.read_float();
    uint32_t contact_count = r.read_u32();
    npc.contact_ids.resize(contact_count);
    for (uint32_t i = 0; i < contact_count; ++i)
        npc.contact_ids[i] = r.read_u32();

    npc.movement_follower_count = r.read_u32();
    npc.home_province_id = r.read_u32();
    npc.current_province_id = r.read_u32();
    npc.travel_status = static_cast<NPCTravelStatus>(r.read_u8());
    npc.status = static_cast<NPCStatus>(r.read_u8());

    // Addiction state (schema v4+). Pre-v4 saves are rejected outright by
    // is_schema_compatible, so this read is unconditional.
    npc.addiction_state.stage = static_cast<AddictionStage>(r.read_u8());
    npc.addiction_state.substance_key = r.read_string();
    npc.addiction_state.tolerance = r.read_float();
    npc.addiction_state.craving = r.read_float();
    npc.addiction_state.consecutive_use_ticks = r.read_u32();
    npc.addiction_state.clean_ticks = r.read_u32();
    npc.addiction_state.supply_gap_ticks = r.read_u32();
    npc.addiction_state.relapse_probability = r.read_float();
    // Schema v15+: addiction-local withdrawal_health + terminal_ticks. v4..v14
    // saves lack these trailing fields; leave the AddictionState defaults
    // (withdrawal_health 1.0, terminal_ticks 0) in place for them.
    if (schema_ver >= 15u) {
        npc.addiction_state.withdrawal_health = r.read_float();
        npc.addiction_state.terminal_ticks = r.read_u32();
    }
    // Schema v16: demographic age. Older saves keep the default (30).
    if (schema_ver >= 16u) {
        npc.age_years = r.read_float();
    }
    // Schema v18: first-class InvestigatorMeter. Older saves keep defaults.
    if (schema_ver >= 18u) {
        npc.investigator_meter.current_level = r.read_float();
        npc.investigator_meter.status = static_cast<InvestigatorMeterStatus>(r.read_u8());
        npc.investigator_meter.target_npc_id = r.read_u32();
        npc.investigator_meter.opened_tick = r.read_u32();
        npc.investigator_meter.case_escalated = r.read_bool();
    }
    // Schema v20: livelihood occupation (commons economy). Older saves default to 0.
    if (schema_ver >= 20u) {
        npc.occupation = static_cast<uint16_t>(r.read_u32());
    }
    return npc;
}

EvidenceToken read_evidence_token(ByteReader& r) {
    EvidenceToken e{};
    e.id = r.read_u32();
    e.type = static_cast<EvidenceType>(r.read_u8());
    e.source_npc_id = r.read_u32();
    e.target_npc_id = r.read_u32();
    e.actionability = r.read_float();
    e.decay_rate = r.read_float();
    e.created_tick = r.read_u32();
    e.province_id = r.read_u32();
    e.is_active = r.read_bool();
    return e;
}

ObligationNode read_obligation(ByteReader& r) {
    ObligationNode o{};
    o.id = r.read_u32();
    o.creditor_npc_id = r.read_u32();
    o.debtor_npc_id = r.read_u32();
    o.favor_type = static_cast<FavorType>(r.read_u8());
    o.weight = r.read_float();
    o.created_tick = r.read_u32();
    o.is_active = r.read_bool();
    return o;
}

RegionalMarket read_market(ByteReader& r) {
    RegionalMarket m{};
    m.good_id = r.read_u32();
    m.province_id = r.read_u32();
    m.spot_price = r.read_float();
    m.equilibrium_price = r.read_float();
    m.adjustment_rate = r.read_float();
    m.supply = r.read_float();
    m.demand_buffer = r.read_float();
    m.import_price_ceiling = r.read_float();
    m.export_price_floor = r.read_float();
    return m;
}

NPCBusiness read_business(ByteReader& r) {
    NPCBusiness b{};
    b.id = r.read_u32();
    b.sector = static_cast<BusinessSector>(r.read_u8());
    b.profile = static_cast<BusinessProfile>(r.read_u8());
    b.cash = r.read_float();
    b.revenue_per_tick = r.read_float();
    b.cost_per_tick = r.read_float();
    b.market_share = r.read_float();
    b.strategic_decision_tick = r.read_u32();
    b.dispatch_day_offset = r.read_u8();
    b.actor_tech_state.effective_tech_tier = r.read_float();
    b.criminal_sector = r.read_bool();
    b.province_id = r.read_u32();
    b.regulatory_violation_severity = r.read_float();
    b.default_activity_scope = static_cast<VisibilityScope>(r.read_u8());
    b.owner_id = r.read_u32();
    b.deferred_salary_liability = r.read_float();
    b.accounts_payable_float = r.read_float();
    return b;
}

Province read_province(ByteReader& r, uint32_t schema_ver) {
    Province p{};
    p.h3_index = r.read_u64();
    p.id = r.read_u32();
    p.fictional_name = r.read_string();
    p.real_world_reference = r.read_string();

    p.geography = read_geography(r);
    p.climate = read_climate(r);

    uint32_t dep_count = r.read_u32();
    p.deposits.resize(dep_count);
    for (uint32_t i = 0; i < dep_count; ++i)
        p.deposits[i] = read_resource_deposit(r, schema_ver);

    p.demographics = read_demographics(r);
    p.infrastructure_rating = r.read_float();
    p.agricultural_productivity = r.read_float();
    p.energy_cost_baseline = r.read_float();
    p.trade_openness = r.read_float();

    p.lod_level = static_cast<SimulationLOD>(r.read_u8());
    p.community = read_community(r);
    p.political = read_political(r);
    p.conditions = read_conditions(r);

    uint32_t npc_id_count = r.read_u32();
    p.significant_npc_ids.resize(npc_id_count);
    for (uint32_t i = 0; i < npc_id_count; ++i)
        p.significant_npc_ids[i] = r.read_u32();

    bool has_cohort = r.read_bool();
    if (has_cohort) {
        p.cohort_stats = std::make_unique<RegionCohortStats>();
        p.cohort_stats->total_population = r.read_u32();
        p.cohort_stats->median_age = r.read_float();
        p.cohort_stats->working_age_fraction = r.read_float();
        p.cohort_stats->dependency_ratio = r.read_float();
        // v5 additions — migrated population-fraction monitors:
        p.cohort_stats->addiction_rate = r.read_float();
        p.cohort_stats->crime_rate = r.read_float();
        p.cohort_stats->criminal_dominance_index = r.read_float();
        p.cohort_stats->formal_employment_rate = r.read_float();
        p.cohort_stats->sick_rate = r.read_float();
        p.cohort_stats->homeless_rate = r.read_float();
        p.cohort_stats->unemployment_rate = r.read_float();
        // v19: commons subsistence food surplus. Older saves default to 1.0 ("fed").
        if (schema_ver >= 19u) {
            p.cohort_stats->subsistence_surplus_ratio = r.read_float();
        }
        // v23: generational population hardiness. Older saves default to 1.0.
        if (schema_ver >= 23u) {
            p.cohort_stats->hardiness = r.read_float();
        }
        // v24: granary food store. Older saves default to 0 (no reserves).
        if (schema_ver >= 24u) {
            p.cohort_stats->food_store = r.read_float();
        }
        // v26: freed stratum, built capital, soil fertility, written corpus. Older
        // saves default to 0 for the stocks and 1.0 for soil (pristine, set by the
        // struct default) — the modules rebuild the derived ones on the next tick.
        if (schema_ver >= 26u) {
            p.cohort_stats->specialist_fraction = r.read_float();
            p.cohort_stats->productive_capital = r.read_float();
            p.cohort_stats->soil_health = r.read_float();
            p.cohort_stats->codified_knowledge = r.read_float();
        }
        // v27: plague susceptibility. Older saves default to 1.0 (the struct default:
        // fully susceptible), which is the right reading — a save from before this
        // existed carries no record of a population having met the disease.
        if (schema_ver >= 27u) {
            p.cohort_stats->plague_susceptible_fraction = r.read_float();
        }
        // v28: asabiya. Older saves default to the seed (the struct default), which is
        // the right reading — a save from before this existed records no frontier history.
        if (schema_ver >= 28u) {
            p.cohort_stats->asabiya = r.read_float();
        }
        // v29: the reference wage. Older saves default to 1.0 (exactly fed), which is the
        // neutral reading for a save that records no memory of better times.
        if (schema_ver >= 29u) {
            p.cohort_stats->wage_reference = r.read_float();
        }
        // v30: per-province knowledge. Older saves default to 0; the next tick's diffusion
        // pulls each province back toward whatever its neighbours know, which is the right
        // recovery for a save that recorded only a global figure.
        if (schema_ver >= 30u) {
            p.cohort_stats->knowledge_level = r.read_float();
        }
        // v31: standing wild biomass. Older saves default to 1.0 (climax, the struct
        // default) — a save from before this existed carries no record of clearance.
        if (schema_ver >= 31u) {
            p.cohort_stats->forest_health = r.read_float();
            p.cohort_stats->topsoil = r.read_float();
        }
        // v32: the technique a province actually holds. Older saves default to neutral and
        // climb back toward what they know and have over a generation, which is the right
        // recovery for a save that recorded no such stock.
        if (schema_ver >= 32u) {
            p.cohort_stats->tech_food_mult = r.read_float();
            p.cohort_stats->tech_mortality_mult = r.read_float();
            p.cohort_stats->tech_knowledge_mult = r.read_float();
        }
        // v33: nutrition, health and schooling. Older saves default to a well-fed, healthy,
        // unschooled people — which is what a world with no record of its own condition is.
        if (schema_ver >= 33u) {
            p.cohort_stats->nutrition = r.read_float();
            p.cohort_stats->health = r.read_float();
            p.cohort_stats->schooling = r.read_float();
        }
        // v16: background-population cohorts + aggregates. v7..v15 saves lack
        // these; cohorts stay empty (population_aging re-seeds nothing, but
        // world_generator seeds fresh worlds).
        if (schema_ver >= 16u) {
            p.cohort_stats->mean_income = r.read_float();
            p.cohort_stats->gini_coefficient = r.read_float();
            p.cohort_stats->regional_wage_anchor = r.read_float();
            uint32_t cohort_count = r.read_u32();
            for (uint32_t i = 0; i < cohort_count; ++i) {
                auto group = static_cast<DemographicGroup>(r.read_u8());
                PopulationCohort c;
                c.group = group;
                c.size = r.read_u32();
                c.median_income = r.read_float();
                c.education_level = r.read_float();
                c.employment_rate = r.read_float();
                c.political_lean = r.read_float();
                c.grievance_contribution = r.read_float();
                c.addiction_prevalence = r.read_float();
                p.cohort_stats->cohorts[group] = c;
            }
        }
    } else {
        p.cohort_stats.reset();
    }

    p.has_karst = r.read_bool();
    p.historical_trauma_index = r.read_float();
    p.region_id = r.read_u32();
    p.nation_id = r.read_u32();

    uint32_t link_count = r.read_u32();
    p.links.resize(link_count);
    for (uint32_t i = 0; i < link_count; ++i)
        p.links[i] = read_province_link(r);

    uint32_t market_id_count = r.read_u32();
    p.market_ids.resize(market_id_count);
    for (uint32_t i = 0; i < market_id_count; ++i)
        p.market_ids[i] = r.read_u32();

    // v25: the full FisheriesProfile. v24 saves keep the struct defaults
    // (NoAccess, K = 0) — the same landlocked state they had in memory.
    if (schema_ver >= 25u) {
        p.fisheries.access_type = static_cast<FishingAccessType>(r.read_u8());
        p.fisheries.carrying_capacity = r.read_float();
        p.fisheries.current_stock = r.read_float();
        p.fisheries.max_sustainable_yield = r.read_float();
        p.fisheries.intrinsic_growth_rate = r.read_float();
        p.fisheries.seasonal_closure = r.read_float();
        p.fisheries.is_migratory = r.read_bool();
    }

    return p;
}

NationPoliticalCycleState read_nation_political(ByteReader& r, uint32_t schema_ver) {
    NationPoliticalCycleState p{};
    p.current_administration_tick = r.read_u32();
    p.national_approval = r.read_float();
    p.election_campaign_active = r.read_bool();
    p.next_election_tick = r.read_u32();
    // v25: national_legitimacy. Older saves keep the 0.5 default and re-converge
    // on the provincial target over ~20 ticks of EMA.
    if (schema_ver >= 25u) {
        p.national_legitimacy = r.read_float();
    }
    return p;
}

Nation read_nation(ByteReader& r, uint32_t schema_ver) {
    Nation n{};
    n.id = r.read_u32();
    n.name = r.read_string();
    n.currency_code = r.read_string();
    n.government_type = static_cast<GovernmentType>(r.read_u8());
    n.political_cycle = read_nation_political(r, schema_ver);

    uint32_t prov_count = r.read_u32();
    n.province_ids.resize(prov_count);
    for (uint32_t i = 0; i < prov_count; ++i)
        n.province_ids[i] = r.read_u32();

    n.corporate_tax_rate = r.read_float();
    n.income_tax_rate_top_bracket = r.read_float();

    uint32_t diplo_count = r.read_u32();
    for (uint32_t i = 0; i < diplo_count; ++i) {
        uint32_t k = r.read_u32();
        float v = r.read_float();
        n.diplomatic_relations[k] = v;
    }

    n.tariff_schedule = nullptr;

    bool has_lod1 = r.read_bool();
    if (has_lod1) {
        Lod1NationProfile lp{};
        lp.export_margin = r.read_float();
        lp.import_premium = r.read_float();
        lp.trade_openness = r.read_float();
        lp.tech_tier_modifier = r.read_float();
        lp.population_modifier = r.read_float();
        lp.research_investment = r.read_float();
        lp.current_tier = r.read_u8();
        lp.stability_delta_this_month = r.read_float();
        lp.climate_stress_aggregate = r.read_float();
        lp.climate_vulnerability = r.read_float();
        lp.geographic_centroid_lat = r.read_float();
        lp.geographic_centroid_lon = r.read_float();
        lp.lod1_transit_variability_multiplier = r.read_float();
        lp.archetype = r.read_string();
        n.lod1_profile = lp;
    } else {
        n.lod1_profile = std::nullopt;
    }

    return n;
}

CalendarEntry read_calendar_entry(ByteReader& r) {
    CalendarEntry e{};
    e.id = r.read_u32();
    e.start_tick = r.read_u32();
    e.duration_ticks = r.read_u32();
    e.type = static_cast<CalendarEntryType>(r.read_u8());
    e.npc_id = r.read_u32();
    e.player_committed = r.read_bool();
    e.mandatory = r.read_bool();
    e.deadline_consequence.relationship_penalty = r.read_float();
    e.deadline_consequence.npc_initiative = r.read_bool();
    e.deadline_consequence.consequence_type = static_cast<ConsequenceType>(r.read_u8());
    e.deadline_consequence.consequence_severity = r.read_float();
    e.deadline_consequence.consequence_delay_ticks = r.read_u32();
    e.deadline_consequence.default_outcome_description = r.read_string();
    e.scene_card_id = r.read_u32();
    return e;
}

SceneCard read_scene_card(ByteReader& r, uint32_t schema_ver) {
    SceneCard s{};
    s.id = r.read_u32();
    s.type = static_cast<SceneCardType>(r.read_u8());
    s.setting = static_cast<SceneSetting>(r.read_u8());
    s.npc_id = r.read_u32();
    uint32_t dlg_count = r.read_u32();
    s.dialogue.resize(dlg_count);
    for (uint32_t i = 0; i < dlg_count; ++i) {
        s.dialogue[i].speaker_npc_id = r.read_u32();
        s.dialogue[i].text = r.read_string();
        s.dialogue[i].emotional_tone = r.read_float();
    }
    uint32_t choice_count = r.read_u32();
    s.choices.resize(choice_count);
    for (uint32_t i = 0; i < choice_count; ++i) {
        s.choices[i].id = r.read_u32();
        s.choices[i].label = r.read_string();
        s.choices[i].description = r.read_string();
        s.choices[i].consequence_id = r.read_u32();
    }
    s.npc_presentation_state = r.read_float();
    s.is_authored = r.read_bool();
    s.chosen_choice_id = r.read_u32();
    if (schema_ver >= 34) {
        s.card_class = static_cast<CardClass>(r.read_u8());
        s.created_tick = r.read_u32();
        s.expires_tick = r.read_u32();
        s.default_choice_id = r.read_u32();
        s.resolved_tick = r.read_u32();
    }
    // Pre-v34 saves carry no card class: they load as ambient (the struct
    // default), which is the safe reading — an ambient card never expires and
    // never blocks, so an old save cannot resurrect a card the player is
    // unable to clear.
    return s;
}

PlayerCharacter read_player(ByteReader& r) {
    PlayerCharacter p{};
    p.id = r.read_u32();
    p.background = static_cast<Background>(r.read_u8());
    for (auto& t : p.traits)
        t = static_cast<Trait>(r.read_u8());
    p.starting_province_id = r.read_u32();

    p.health.current_health = r.read_float();
    p.health.lifespan_projection = r.read_float();
    p.health.base_lifespan = r.read_float();
    p.health.exhaustion_accumulator = r.read_float();
    p.health.degradation_rate = r.read_float();

    p.age = r.read_float();

    p.reputation.public_business = r.read_float();
    p.reputation.public_political = r.read_float();
    p.reputation.public_social = r.read_float();
    p.reputation.street = r.read_float();

    p.wealth = r.read_float();
    p.net_assets = r.read_float();

    uint32_t skill_count = r.read_u32();
    p.skills.resize(skill_count);
    for (uint32_t i = 0; i < skill_count; ++i) {
        p.skills[i].domain = static_cast<SkillDomain>(r.read_u8());
        p.skills[i].level = r.read_float();
        p.skills[i].decay_rate = r.read_float();
        p.skills[i].last_exercise_tick = r.read_u32();
    }

    uint32_t ea_count = r.read_u32();
    p.evidence_awareness_map.resize(ea_count);
    for (uint32_t i = 0; i < ea_count; ++i) {
        p.evidence_awareness_map[i].token_id = r.read_u32();
        p.evidence_awareness_map[i].discovery_tick = r.read_u32();
        p.evidence_awareness_map[i].source_npc_id = r.read_u32();
    }

    uint32_t on_count = r.read_u32();
    p.obligation_node_ids.resize(on_count);
    for (uint32_t i = 0; i < on_count; ++i)
        p.obligation_node_ids[i] = r.read_u32();

    uint32_t ce_count = r.read_u32();
    p.calendar_entry_ids.resize(ce_count);
    for (uint32_t i = 0; i < ce_count; ++i)
        p.calendar_entry_ids[i] = r.read_u32();

    p.residence_id = r.read_u32();
    p.partner_npc_id = r.read_u32();
    uint32_t child_count = r.read_u32();
    p.children_npc_ids.resize(child_count);
    for (uint32_t i = 0; i < child_count; ++i)
        p.children_npc_ids[i] = r.read_u32();
    p.designated_heir_npc_id = r.read_u32();

    uint32_t rel_count = r.read_u32();
    p.relationships.resize(rel_count);
    for (uint32_t i = 0; i < rel_count; ++i)
        p.relationships[i] = read_relationship(r);

    p.network_health.overall_score = r.read_float();
    p.network_health.network_reach = r.read_float();
    p.network_health.network_density = r.read_float();
    p.network_health.vulnerability = r.read_float();
    p.movement_follower_count = r.read_u32();

    uint32_t ms_count = r.read_u32();
    p.milestone_log.resize(ms_count);
    for (uint32_t i = 0; i < ms_count; ++i) {
        p.milestone_log[i].type = static_cast<MilestoneType>(r.read_u8());
        p.milestone_log[i].achieved_tick = r.read_u32();
        p.milestone_log[i].context_summary = r.read_string();
        p.achieved_milestones.insert(p.milestone_log[i].type);
    }

    p.home_province_id = r.read_u32();
    p.current_province_id = r.read_u32();
    p.travel_status = static_cast<NPCTravelStatus>(r.read_u8());

    p.restoration_history.restoration_count = r.read_u32();
    uint32_t rr_count = r.read_u32();
    p.restoration_history.records.resize(rr_count);
    for (uint32_t i = 0; i < rr_count; ++i) {
        p.restoration_history.records[i].restoration_index = r.read_u32();
        p.restoration_history.records[i].restored_to_tick = r.read_u32();
        p.restoration_history.records[i].restoration_real_tick = r.read_u32();
        p.restoration_history.records[i].ticks_erased = r.read_u32();
        p.restoration_history.records[i].tier_applied = r.read_u8();
    }

    uint32_t mod_count = r.read_u32();
    p.calendar_capacity_modifiers.resize(mod_count);
    for (uint32_t i = 0; i < mod_count; ++i) {
        p.calendar_capacity_modifiers[i].delta = r.read_float();
        p.calendar_capacity_modifiers[i].expires_tick = r.read_u32();
        p.calendar_capacity_modifiers[i].source = static_cast<ModifierSource>(r.read_u8());
    }

    p.ironman_eligible = r.read_bool();
    return p;
}

DeferredWorkQueue read_deferred_work_queue(ByteReader& r) {
    DeferredWorkQueue queue;
    uint32_t count = r.read_u32();
    for (uint32_t i = 0; i < count; ++i) {
        DeferredWorkItem item{};
        item.due_tick = r.read_u32();
        item.type = static_cast<WorkType>(r.read_u8());
        item.subject_id = r.read_u32();
        uint8_t variant_idx = r.read_u8();
        switch (variant_idx) {
            case 0:
                item.payload = EmptyPayload{};
                break;
            case 1: {
                ConsequencePayload cp{};
                cp.consequence_id = r.read_u32();
                item.payload = cp;
                break;
            }
            case 2: {
                TransitPayload tp{};
                tp.shipment_id = r.read_u32();
                tp.destination_province_id = r.read_u32();
                item.payload = tp;
                break;
            }
            case 3: {
                NPCRelationshipDecayPayload np{};
                np.npc_id = r.read_u32();
                item.payload = np;
                break;
            }
            case 4: {
                EvidenceDecayPayload ep{};
                ep.evidence_token_id = r.read_u32();
                item.payload = ep;
                break;
            }
            case 5: {
                NPCBusinessDecisionPayload bp{};
                bp.business_id = r.read_u32();
                item.payload = bp;
                break;
            }
            case 6: {
                MarketRecomputePayload mp{};
                mp.good_id = r.read_u32();
                mp.region_id = r.read_u32();
                item.payload = mp;
                break;
            }
            case 7: {
                InvestigatorMeterPayload ip{};
                ip.npc_id = r.read_u32();
                item.payload = ip;
                break;
            }
            case 8: {
                MaturationPayload mp{};
                mp.business_id = r.read_u32();
                mp.node_key = r.read_u32();
                item.payload = mp;
                break;
            }
            case 9: {
                CommercializePayload cp{};
                cp.business_id = r.read_u32();
                cp.node_key = r.read_u32();
                cp.decision = r.read_u8();
                item.payload = cp;
                break;
            }
            case 10: {
                PlayerTravelPayload tp{};
                tp.destination_province_id = r.read_u32();
                item.payload = tp;
                break;
            }
            default:
                item.payload = EmptyPayload{};
                break;
        }
        queue.push(item);
    }
    return queue;
}

TariffSchedule read_tariff_schedule(ByteReader& r) {
    TariffSchedule ts{};
    ts.nation_id = r.read_u32();
    uint32_t rate_count = r.read_u32();
    for (uint32_t i = 0; i < rate_count; ++i) {
        uint32_t k = r.read_u32();
        float v = r.read_float();
        ts.good_tariff_rates[k] = v;
    }
    ts.default_tariff_rate = r.read_float();
    uint32_t ta_count = r.read_u32();
    ts.trade_agreements.resize(ta_count);
    for (uint32_t i = 0; i < ta_count; ++i) {
        ts.trade_agreements[i].partner_nation_id = r.read_u32();
        ts.trade_agreements[i].tariff_reduction = r.read_float();
        ts.trade_agreements[i].signed_tick = r.read_u32();
        ts.trade_agreements[i].expires_tick = r.read_u32();
        ts.trade_agreements[i].is_active = r.read_bool();
    }
    return ts;
}

NationalTradeOffer read_trade_offer(ByteReader& r) {
    NationalTradeOffer o{};
    o.nation_id = r.read_u32();
    o.tick_generated = r.read_u32();
    uint32_t exp_count = r.read_u32();
    o.exports.resize(exp_count);
    for (uint32_t i = 0; i < exp_count; ++i) {
        o.exports[i].good_id = r.read_u32();
        o.exports[i].quantity_available = r.read_float();
        o.exports[i].offer_price = r.read_float();
    }
    uint32_t imp_count = r.read_u32();
    o.imports.resize(imp_count);
    for (uint32_t i = 0; i < imp_count; ++i) {
        o.imports[i].good_id = r.read_u32();
        o.imports[i].quantity_available = r.read_float();
        o.imports[i].offer_price = r.read_float();
    }
    return o;
}

}  // anonymous namespace

// ═════════════════════════════════════════════════════════════════════════════
// PersistenceModule — static method implementations
// ═════════════════════════════════════════════════════════════════════════════

uint32_t PersistenceModule::compute_checksum(const uint8_t* data, size_t length) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (int j = 0; j < 8; ++j) {
            if (crc & 1) {
                crc = (crc >> 1) ^ 0xEDB88320;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

bool PersistenceModule::is_schema_compatible(uint32_t saved_version, uint32_t current_version) {
    // Floor: MIN_SUPPORTED_SCHEMA_VERSION (24). Pre-renumbering saves are
    // REJECTED, not migrated.
    //
    // The era byte (GlobalTechnologyState::current_era, plus every
    // era_available / era_unlock gate keyed to it) was re-based twice as the
    // timeline grew: the modern era moved from index 1 to 5 to 8. The first
    // re-base coincided with a bump (v18, data-driven era catalog); the SECOND
    // one landed inside schema v23 with no bump at all. So v23 saves exist with
    // two mutually exclusive meanings for the same byte — era 5 means "modern"
    // in one and "Medieval" in the other — and the save carries nothing that
    // distinguishes them. No version-keyed remap can disambiguate, and guessing
    // would drop a modern world into the Middle Ages (or the reverse) while
    // reporting a clean load. v24 is the first version written entirely under
    // the current numbering, so it is the floor.
    //
    // Older byte-layout bumps (v3 catalog, v4 addiction footer, v5 cohort_stats
    // migration, v6 currency/facility/technology footers, v7 module-state
    // section, v8..v14 trailing queues) are subsumed by this floor. V1 is
    // pre-release, so raising the floor affects no shipped saves.
    if (saved_version < MIN_SUPPORTED_SCHEMA_VERSION)
        return false;
    return saved_version <= current_version;
}

bool PersistenceModule::needs_migration(uint32_t saved_version, uint32_t current_version) {
    return saved_version < current_version;
}

bool PersistenceModule::is_save_allowed(bool cross_province_buffer_empty) {
    return cross_province_buffer_empty;
}

RestoreResult PersistenceModule::check_restore_preconditions(bool is_ironman, bool is_restoring) {
    if (is_ironman)
        return RestoreResult::locked_ironman_mode;
    if (is_restoring)
        return RestoreResult::already_restoring;
    return RestoreResult::success;
}

bool PersistenceModule::is_snapshot_tick(uint32_t current_tick) {
    return (current_tick % SNAPSHOT_INTERVAL) == 0;
}

uint8_t PersistenceModule::compute_disruption_tier(uint32_t restoration_count) {
    if (restoration_count == 0)
        return 0;
    if (restoration_count <= 2)
        return 1;
    if (restoration_count <= 5)
        return 2;
    return 3;
}

// ═════════════════════════════════════════════════════════════════════════════
// serialize — WorldState -> LZ4-compressed flat binary
// ═════════════════════════════════════════════════════════════════════════════

std::vector<uint8_t> PersistenceModule::serialize(const WorldState& state) {
    static const std::vector<const ITickModule*> kNoModules{};
    return serialize(state, kNoModules);
}

std::vector<uint8_t> PersistenceModule::serialize(const WorldState& state,
                                                  const std::vector<const ITickModule*>& modules) {
    ByteWriter w;

    // --- Global scalars ---
    w.write_u32(state.current_tick);
    w.write_u64(state.world_seed);
    w.write_u32(state.ticks_this_session);
    w.write_u8(static_cast<uint8_t>(state.game_mode));
    w.write_u32(state.current_schema_version);
    w.write_bool(state.network_health_dirty);
    // Schema v2: monotonic player-action sequence counter. Persisted so saves
    // do not restart sequence numbering and risk colliding with action ids
    // already journaled in the same save lineage. See
    // docs/design/EconLife_PlayerDelta_Semantics_v1.md issue #11.
    w.write_u32(state.next_action_sequence);

    // --- Goods catalog (schema v3) ---
    // Embedded so deserialised worlds hold the same string→numeric_id
    // mapping as when they were saved, which is what the modules' market
    // deltas key on. Empty catalog (e.g. test worlds without CSV data)
    // serialises as a 0-count.
    if (state.goods_catalog) {
        const auto& goods = state.goods_catalog->goods();
        w.write_u32(static_cast<uint32_t>(goods.size()));
        for (const auto& g : goods) {
            w.write_u32(g.numeric_id);
            w.write_string(g.good_id);
            w.write_string(g.display_name);
            w.write_u8(g.tier);
            w.write_string(g.unit);
            w.write_string(g.category);
            w.write_float(g.base_price);
            w.write_bool(g.perishable);
            w.write_bool(g.illegal);
            w.write_u8(g.era_available);
        }
    } else {
        w.write_u32(0u);
    }

    // --- Nations ---
    w.write_u32(static_cast<uint32_t>(state.nations.size()));
    for (const auto& n : state.nations)
        write_nation(w, n);

    // --- Provinces ---
    w.write_u32(static_cast<uint32_t>(state.provinces.size()));
    for (const auto& p : state.provinces)
        write_province(w, p);

    // --- Regions ---
    w.write_u32(static_cast<uint32_t>(state.region_groups.size()));
    for (const auto& r : state.region_groups) {
        w.write_u32(r.id);
        w.write_string(r.fictional_name);
        w.write_u32(r.nation_id);
        w.write_u32(static_cast<uint32_t>(r.province_ids.size()));
        for (uint32_t pid : r.province_ids)
            w.write_u32(pid);
    }

    // --- NPCs ---
    w.write_u32(static_cast<uint32_t>(state.significant_npcs.size()));
    for (const auto& npc : state.significant_npcs)
        write_npc(w, npc);

    w.write_u32(static_cast<uint32_t>(state.named_background_npcs.size()));
    for (const auto& npc : state.named_background_npcs)
        write_npc(w, npc);

    // --- Player ---
    bool has_player = (state.player != nullptr);
    w.write_bool(has_player);
    if (has_player)
        write_player(w, *state.player);

    // --- Economy ---
    w.write_u32(static_cast<uint32_t>(state.regional_markets.size()));
    for (const auto& m : state.regional_markets)
        write_market(w, m);

    w.write_u32(static_cast<uint32_t>(state.npc_businesses.size()));
    for (const auto& b : state.npc_businesses)
        write_business(w, b);

    // --- Evidence ---
    w.write_u32(static_cast<uint32_t>(state.evidence_pool.size()));
    for (const auto& e : state.evidence_pool)
        write_evidence_token(w, e);

    // --- DeferredWorkQueue ---
    write_deferred_work_queue(w, state.deferred_work_queue);

    // --- Consequence queue (schema v17) ---
    w.write_u32(static_cast<uint32_t>(state.consequence_queue.size()));
    for (const auto& e : state.consequence_queue) {
        w.write_u32(e.id);
        w.write_u8(static_cast<uint8_t>(e.category));
        w.write_u32(e.source_npc_id);
        w.write_u32(e.target_id);
        w.write_u32(e.province_id);
        w.write_u32(e.scheduled_tick);
        w.write_bool(e.fired);
        w.write_bool(e.cancelled);
    }

    // --- Obligation network ---
    w.write_u32(static_cast<uint32_t>(state.obligation_network.size()));
    for (const auto& o : state.obligation_network)
        write_obligation(w, o);

    // --- Calendar ---
    w.write_u32(static_cast<uint32_t>(state.calendar.size()));
    for (const auto& c : state.calendar)
        write_calendar_entry(w, c);

    // --- Scene cards ---
    w.write_u32(static_cast<uint32_t>(state.pending_scene_cards.size()));
    for (const auto& s : state.pending_scene_cards)
        write_scene_card(w, s);
    w.write_u32(state.next_scene_card_id);      // v34: monotonic card id allocator
    w.write_u32(state.next_calendar_entry_id);  // v34: monotonic calendar id allocator

    // --- Trade infrastructure ---
    w.write_u32(static_cast<uint32_t>(state.tariff_schedules.size()));
    for (const auto& ts : state.tariff_schedules)
        write_tariff_schedule(w, ts);

    w.write_u32(static_cast<uint32_t>(state.lod1_trade_offers.size()));
    for (const auto& o : state.lod1_trade_offers)
        write_trade_offer(w, o);

    // lod2_price_index
    bool has_lod2 = (state.lod2_price_index != nullptr);
    w.write_bool(has_lod2);
    if (has_lod2) {
        w.write_u32(state.lod2_price_index->last_updated_tick);
        w.write_u32(static_cast<uint32_t>(state.lod2_price_index->lod2_price_modifier.size()));
        for (const auto& [k, v] : state.lod2_price_index->lod2_price_modifier) {
            w.write_u32(k);
            w.write_float(v);
        }
    }

    write_lod1_stats(w, state.lod1_national_stats);
    write_route_table(w, state.province_route_table);

    // --- v6: currencies, facilities, technology ---
    w.write_u32(static_cast<uint32_t>(state.currencies.size()));
    for (const auto& c : state.currencies)
        write_currency_record(w, c);

    w.write_u32(static_cast<uint32_t>(state.facilities.size()));
    for (const auto& f : state.facilities)
        write_facility(w, f);

    write_global_technology_state(w, state.technology);

    // v22: the world's physical hazard settings (7 floats).
    w.write_float(state.hazard_settings.gravity_g);
    w.write_float(state.hazard_settings.disease);
    w.write_float(state.hazard_settings.predators);
    w.write_float(state.hazard_settings.radiation);
    w.write_float(state.hazard_settings.seasonality);
    w.write_float(state.hazard_settings.geology);
    w.write_float(state.hazard_settings.atmosphere);

    // --- v7: module-private state section ---
    // Each module that overrides serialize_state appends its payload here.
    // Format: u32 count, then per module: string name + u32 payload size +
    // payload bytes. The count is always written (0 when modules is empty
    // or no module emits state), so the section header is present even
    // when there's no opt-in.
    {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> blocks;
        blocks.reserve(modules.size());
        for (const ITickModule* mod : modules) {
            if (!mod)
                continue;
            std::vector<uint8_t> payload;
            mod->serialize_state(payload);
            if (!payload.empty()) {
                blocks.emplace_back(std::string(mod->name()), std::move(payload));
            }
        }
        w.write_u32(static_cast<uint32_t>(blocks.size()));
        for (const auto& [n, p] : blocks) {
            w.write_string(n);
            w.write_u32(static_cast<uint32_t>(p.size()));
            for (uint8_t b : p)
                w.write_u8(b);
        }
    }

    // --- v8: pending_random_event_triggers ---
    // Cross-tick trigger queue. Written even when empty so the section
    // header is always present. Entry order is preserved (consumer
    // processes them in insertion order).
    {
        const auto& queue = state.pending_random_event_triggers;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& t : queue) {
            w.write_string(t.template_key);
            w.write_u32(t.province_id);
            w.write_float(t.severity);
        }
    }

    // --- v9: pending_transactions (real-estate Phase 2) ---
    //         Extended in v10 with Phase 4 mortgage payment fields.
    {
        const auto& queue = state.pending_transactions;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& t : queue) {
            w.write_u32(t.id);
            w.write_u32(t.property_id);
            w.write_u32(t.buyer_id);
            w.write_u32(t.seller_id);
            w.write_float(t.offer_price);
            w.write_u32(t.offered_tick);
            w.write_u32(t.close_tick);
            w.write_u8(static_cast<uint8_t>(t.stage));
            // v10: Phase 4 mortgage fields.
            w.write_u8(static_cast<uint8_t>(t.payment_method));
            w.write_float(t.down_payment_fraction);
            w.write_float(t.interest_rate);
            w.write_u32(t.loan_maturity_ticks);
        }
    }

    // --- v11: pending_property_foreclosures (real-estate Phase 5) ---
    // Cross-tick queue. Order preserved.
    {
        const auto& queue = state.pending_property_foreclosures;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& f : queue) {
            w.write_u32(f.loan_id);
            w.write_u32(f.property_id);
            w.write_u32(f.borrower_id);
            w.write_u32(f.lender_id);
        }
    }

    // --- v12: active_auctions (real-estate Phase 6) ---
    // Open auctions outlive ticks; bids preserved in order.
    {
        const auto& queue = state.active_auctions;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& a : queue) {
            w.write_u32(a.id);
            w.write_u32(a.asset_id);
            w.write_u32(a.consigner_id);
            w.write_float(a.reserve_price);
            w.write_u32(a.opened_tick);
            w.write_u32(a.closes_tick);
            w.write_u8(static_cast<uint8_t>(a.status));
            w.write_u32(a.current_high_bidder_id);
            w.write_float(a.current_high_bid);
            w.write_u32(static_cast<uint32_t>(a.bids.size()));
            for (const auto& b : a.bids) {
                w.write_u32(b.bidder_id);
                w.write_float(b.bid_amount);
                w.write_u32(b.placed_tick);
            }
        }
    }

    // --- v13: pending_business_acquisitions (real-estate Phase 10) ---
    {
        const auto& queue = state.pending_business_acquisitions;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& a : queue) {
            w.write_u32(a.id);
            w.write_u32(a.business_id);
            w.write_u32(a.buyer_id);
            w.write_u32(a.seller_id);
            w.write_float(a.price);
            w.write_u32(a.offered_tick);
            w.write_u32(a.close_tick);
            w.write_u8(static_cast<uint8_t>(a.stage));
            w.write_u8(static_cast<uint8_t>(a.payment_method));
            w.write_float(a.down_payment_fraction);
            w.write_float(a.interest_rate);
            w.write_u32(a.loan_maturity_ticks);
        }
    }

    // --- v14: construction_contracts (real-estate Phase 11) ---
    {
        const auto& queue = state.construction_contracts;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& c : queue) {
            w.write_u32(c.id);
            w.write_u32(c.client_id);
            w.write_u32(c.property_id);
            w.write_string(c.facility_type_key);
            w.write_string(c.recipe_id);
            w.write_u32(static_cast<uint32_t>(c.bids.size()));
            for (const auto& b : c.bids) {
                w.write_u32(b.contractor_business_id);
                w.write_float(b.bid_amount);
                w.write_u32(b.completion_ticks);
            }
            w.write_u32(c.awarded_bid_index);
            w.write_u8(static_cast<uint8_t>(c.stage));
            w.write_u32(c.bidding_deadline_tick);
            w.write_u32(c.expected_completion_tick);
        }
    }

    // --- v37: pending_scene_card_seeds ---
    // Cross-tick card queue. Producers run on both sides of scene_cards in the
    // tick order, so a save taken between the emit and the drain would lose
    // whatever the world was about to say to the player.
    {
        const auto& queue = state.pending_scene_card_seeds;
        w.write_u32(static_cast<uint32_t>(queue.size()));
        for (const auto& seed : queue) {
            w.write_string(seed.card_key);
            w.write_u32(seed.npc_id);
            w.write_u32(static_cast<uint32_t>(seed.params.size()));
            for (const auto& [key, value] : seed.params) {
                w.write_string(key);
                w.write_string(value);
            }
        }
    }

    // --- Uncompressed data ready ---
    const auto& raw = w.data();
    uint32_t raw_size = static_cast<uint32_t>(raw.size());
    uint32_t checksum = compute_checksum(raw.data(), raw.size());

    // --- LZ4 compression ---
    int max_compressed = LZ4_compressBound(static_cast<int>(raw_size));
    std::vector<uint8_t> result(HEADER_SIZE + static_cast<size_t>(max_compressed));

    // Write header
    auto write_le32 = [&](size_t offset, uint32_t v) {
        result[offset] = static_cast<uint8_t>(v & 0xFF);
        result[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        result[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        result[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    write_le32(0, MAGIC_BYTES);
    write_le32(4, CURRENT_SCHEMA_VERSION);
    write_le32(8, raw_size);
    write_le32(12, checksum);

    int compressed_size = LZ4_compress_default(reinterpret_cast<const char*>(raw.data()),
                                               reinterpret_cast<char*>(result.data() + HEADER_SIZE),
                                               static_cast<int>(raw_size), max_compressed);

    result.resize(HEADER_SIZE + static_cast<size_t>(compressed_size));
    return result;
}

// ═════════════════════════════════════════════════════════════════════════════
// deserialize — LZ4-compressed flat binary -> WorldState
// ═════════════════════════════════════════════════════════════════════════════

RestoreResult PersistenceModule::deserialize(const std::vector<uint8_t>& data,
                                             WorldState& out_state) {
    static const std::vector<ITickModule*> kNoModules{};
    return deserialize(data, out_state, kNoModules);
}

RestoreResult PersistenceModule::deserialize(const std::vector<uint8_t>& data,
                                             WorldState& out_state,
                                             const std::vector<ITickModule*>& modules) {
    // Every length in a save file is untrusted input, and the parse path
    // allocates from those lengths (containers sized by a u32 count, the
    // decompression buffer sized by the header). The individual sites bound
    // what they can before allocating; this converts anything that still
    // escapes into the documented rejection instead of a std::terminate on an
    // uncaught bad_alloc (INTERFACE.md: "Memory allocation failure during
    // deserialization: load rejected. Error logged.").
    try {
        return deserialize_body(data, out_state, modules);
    } catch (const std::bad_alloc&) {
        std::fprintf(stderr,
                     "[persistence] load rejected: allocation failed while parsing the save "
                     "(declared length exceeds available memory)\n");
        return RestoreResult::io_error;
    } catch (const std::length_error&) {
        std::fprintf(stderr,
                     "[persistence] load rejected: declared length exceeds the maximum container "
                     "size\n");
        return RestoreResult::io_error;
    }
}

RestoreResult PersistenceModule::deserialize_body(const std::vector<uint8_t>& data,
                                                  WorldState& out_state,
                                                  const std::vector<ITickModule*>& modules) {
    if (data.size() < HEADER_SIZE)
        return RestoreResult::io_error;

    auto read_le32 = [&](size_t offset) -> uint32_t {
        return static_cast<uint32_t>(data[offset]) |
               (static_cast<uint32_t>(data[offset + 1]) << 8) |
               (static_cast<uint32_t>(data[offset + 2]) << 16) |
               (static_cast<uint32_t>(data[offset + 3]) << 24);
    };

    uint32_t magic = read_le32(0);
    if (magic != MAGIC_BYTES)
        return RestoreResult::io_error;

    uint32_t schema_ver = read_le32(4);
    if (schema_ver > CURRENT_SCHEMA_VERSION) {
        std::fprintf(stderr,
                     "[persistence] load rejected: save schema v%u is newer than this build "
                     "(v%u)\n",
                     schema_ver, CURRENT_SCHEMA_VERSION);
        return RestoreResult::schema_too_new;
    }
    if (!is_schema_compatible(schema_ver, CURRENT_SCHEMA_VERSION)) {
        // Below the floor. Not a migration we declined to write — a migration
        // that cannot exist: the era byte was re-based inside v23 without a
        // bump, so a pre-v24 era value is ambiguous. See is_schema_compatible.
        std::fprintf(stderr,
                     "[persistence] load rejected: save schema v%u predates the era renumbering "
                     "(minimum supported v%u). The era index in pre-v%u saves is ambiguous and "
                     "cannot be migrated.\n",
                     schema_ver, MIN_SUPPORTED_SCHEMA_VERSION, MIN_SUPPORTED_SCHEMA_VERSION);
        return RestoreResult::migration_failed;
    }

    uint32_t raw_size = read_le32(8);
    uint32_t expected_checksum = read_le32(12);

    // The declared uncompressed size is NOT checksum-covered — the checksum can
    // only be verified after decompressing into a buffer of this size, so one
    // corrupt header byte would otherwise reach a ~4 GiB allocation. Bound it
    // by what the compressed payload could possibly expand to. This is a
    // property of the LZ4 block format, not a tuning dial: a sequence costs at
    // least 3 bytes (token + 2-byte offset) and each additional match-length
    // extension byte emits at most 255 more bytes, so output can never exceed
    // 255x the payload. The 64 KiB slack covers the short-input constant terms
    // so no legitimate save is ever rejected.
    const size_t payload_size = data.size() - HEADER_SIZE;
    const uint64_t max_decompressed =
        static_cast<uint64_t>(payload_size) * 255ull + (64ull * 1024ull);
    if (static_cast<uint64_t>(raw_size) > max_decompressed) {
        std::fprintf(stderr,
                     "[persistence] load rejected: header declares %u uncompressed bytes but the "
                     "%zu-byte payload can expand to at most %llu (corrupt header)\n",
                     raw_size, payload_size, static_cast<unsigned long long>(max_decompressed));
        return RestoreResult::io_error;
    }

    // Decompress
    std::vector<uint8_t> raw(raw_size);
    int decompressed = LZ4_decompress_safe(reinterpret_cast<const char*>(data.data() + HEADER_SIZE),
                                           reinterpret_cast<char*>(raw.data()),
                                           static_cast<int>(data.size() - HEADER_SIZE),
                                           static_cast<int>(raw_size));

    if (decompressed < 0 || static_cast<uint32_t>(decompressed) != raw_size)
        return RestoreResult::io_error;

    // Verify checksum
    uint32_t actual_checksum = compute_checksum(raw.data(), raw.size());
    if (actual_checksum != expected_checksum)
        return RestoreResult::checksum_mismatch;

    // Parse flat binary
    ByteReader r(raw.data(), raw.size());

    out_state.current_tick = r.read_u32();
    out_state.world_seed = r.read_u64();
    out_state.ticks_this_session = r.read_u32();
    out_state.game_mode = static_cast<GameMode>(r.read_u8());
    out_state.current_schema_version = r.read_u32();
    out_state.network_health_dirty = r.read_bool();
    // Schema v2 added next_action_sequence. v1 saves get 0; this is safe
    // because player_action_queue itself is not persisted (saves are taken
    // between ticks when the queue is drained), so the next enqueued action
    // resumes from 0 without colliding with any in-flight queue entries.
    if (schema_ver >= 2) {
        out_state.next_action_sequence = r.read_u32();
    } else {
        out_state.next_action_sequence = 0;
    }

    // Goods catalog (schema v3+).
    if (schema_ver >= 3) {
        uint32_t goods_count = r.read_u32();
        if (goods_count > 0) {
            auto catalog = std::make_unique<GoodsCatalog>();
            for (uint32_t i = 0; i < goods_count; ++i) {
                GoodDefinition g{};
                g.numeric_id = r.read_u32();
                g.good_id = r.read_string();
                g.display_name = r.read_string();
                g.tier = r.read_u8();
                g.unit = r.read_string();
                g.category = r.read_string();
                g.base_price = r.read_float();
                g.perishable = r.read_bool();
                g.illegal = r.read_bool();
                g.era_available = r.read_u8();
                catalog->push_back_loaded(std::move(g));
            }
            out_state.goods_catalog = std::move(catalog);
        } else {
            // Source had no catalog (or a zero-good one). Always overwrite —
            // deserialize is documented as a full state restore, so leaving
            // a stale catalog on a reused WorldState would silently
            // misroute lookup_good_id() against IDs that no longer mean
            // anything in the restored world.
            out_state.goods_catalog.reset();
        }
    }

    // Nations
    uint32_t nation_count = r.read_u32();
    out_state.nations.resize(nation_count);
    for (uint32_t i = 0; i < nation_count; ++i)
        out_state.nations[i] = read_nation(r, schema_ver);

    // Provinces
    uint32_t prov_count = r.read_u32();
    out_state.provinces.resize(prov_count);
    for (uint32_t i = 0; i < prov_count; ++i)
        out_state.provinces[i] = read_province(r, schema_ver);

    // Regions
    uint32_t region_count = r.read_u32();
    out_state.region_groups.resize(region_count);
    for (uint32_t i = 0; i < region_count; ++i) {
        out_state.region_groups[i].id = r.read_u32();
        out_state.region_groups[i].fictional_name = r.read_string();
        out_state.region_groups[i].nation_id = r.read_u32();
        uint32_t pc = r.read_u32();
        out_state.region_groups[i].province_ids.resize(pc);
        for (uint32_t j = 0; j < pc; ++j)
            out_state.region_groups[i].province_ids[j] = r.read_u32();
    }

    // NPCs
    uint32_t sig_count = r.read_u32();
    out_state.significant_npcs.resize(sig_count);
    for (uint32_t i = 0; i < sig_count; ++i)
        out_state.significant_npcs[i] = read_npc(r, schema_ver);

    uint32_t bg_count = r.read_u32();
    out_state.named_background_npcs.resize(bg_count);
    for (uint32_t i = 0; i < bg_count; ++i)
        out_state.named_background_npcs[i] = read_npc(r, schema_ver);

    // Player
    bool has_player = r.read_bool();
    if (has_player) {
        out_state.player = std::make_unique<PlayerCharacter>(read_player(r));
    } else {
        out_state.player.reset();
    }

    // Markets
    uint32_t market_count = r.read_u32();
    out_state.regional_markets.resize(market_count);
    for (uint32_t i = 0; i < market_count; ++i)
        out_state.regional_markets[i] = read_market(r);

    // Businesses
    uint32_t biz_count = r.read_u32();
    out_state.npc_businesses.resize(biz_count);
    for (uint32_t i = 0; i < biz_count; ++i)
        out_state.npc_businesses[i] = read_business(r);

    // Evidence
    uint32_t ev_count = r.read_u32();
    out_state.evidence_pool.resize(ev_count);
    for (uint32_t i = 0; i < ev_count; ++i)
        out_state.evidence_pool[i] = read_evidence_token(r);

    // DeferredWorkQueue
    out_state.deferred_work_queue = read_deferred_work_queue(r);

    // Consequence queue (schema v17+); older saves have none.
    if (schema_ver >= 17u) {
        uint32_t cq_count = r.read_u32();
        out_state.consequence_queue.resize(cq_count);
        for (uint32_t i = 0; i < cq_count; ++i) {
            ConsequenceEntry e;
            e.id = r.read_u32();
            e.category = static_cast<ConsequenceCategory>(r.read_u8());
            e.source_npc_id = r.read_u32();
            e.target_id = r.read_u32();
            e.province_id = r.read_u32();
            e.scheduled_tick = r.read_u32();
            e.fired = r.read_bool();
            e.cancelled = r.read_bool();
            out_state.consequence_queue[i] = e;
        }
    }

    // Obligations
    uint32_t ob_count = r.read_u32();
    out_state.obligation_network.resize(ob_count);
    for (uint32_t i = 0; i < ob_count; ++i)
        out_state.obligation_network[i] = read_obligation(r);

    // Calendar
    uint32_t cal_count = r.read_u32();
    out_state.calendar.resize(cal_count);
    for (uint32_t i = 0; i < cal_count; ++i)
        out_state.calendar[i] = read_calendar_entry(r);

    // Scene cards
    uint32_t sc_count = r.read_u32();
    out_state.pending_scene_cards.resize(sc_count);
    for (uint32_t i = 0; i < sc_count; ++i)
        out_state.pending_scene_cards[i] = read_scene_card(r, schema_ver);
    if (schema_ver >= 34) {
        out_state.next_scene_card_id = r.read_u32();
        out_state.next_calendar_entry_id = r.read_u32();
    } else {
        // A pre-v34 save has no allocator. Resume past the highest id it holds
        // so a restored card can never be shadowed by a freshly minted one.
        uint32_t next = 1;
        for (const auto& c : out_state.pending_scene_cards) {
            if (c.id >= next)
                next = c.id + 1;
        }
        out_state.next_scene_card_id = next;
        uint32_t next_cal = 1;
        for (const auto& e : out_state.calendar) {
            if (e.id >= next_cal)
                next_cal = e.id + 1;
        }
        out_state.next_calendar_entry_id = next_cal;
    }

    // Tariff schedules
    uint32_t ts_count = r.read_u32();
    out_state.tariff_schedules.resize(ts_count);
    for (uint32_t i = 0; i < ts_count; ++i)
        out_state.tariff_schedules[i] = read_tariff_schedule(r);

    // Trade offers
    uint32_t to_count = r.read_u32();
    out_state.lod1_trade_offers.resize(to_count);
    for (uint32_t i = 0; i < to_count; ++i)
        out_state.lod1_trade_offers[i] = read_trade_offer(r);

    // LOD2 price index
    bool has_lod2 = r.read_bool();
    if (has_lod2) {
        out_state.lod2_price_index = std::make_unique<GlobalCommodityPriceIndex>();
        out_state.lod2_price_index->last_updated_tick = r.read_u32();
        uint32_t lod2_count = r.read_u32();
        for (uint32_t i = 0; i < lod2_count; ++i) {
            uint32_t k = r.read_u32();
            float v = r.read_float();
            out_state.lod2_price_index->lod2_price_modifier[k] = v;
        }
    } else {
        out_state.lod2_price_index.reset();
    }

    // LOD1 stats
    uint32_t l1_count = r.read_u32();
    out_state.lod1_national_stats.clear();
    for (uint32_t i = 0; i < l1_count; ++i) {
        uint32_t nid = r.read_u32();
        Lod1NationStats ns{};
        uint32_t prod_count = r.read_u32();
        for (uint32_t j = 0; j < prod_count; ++j) {
            uint32_t k = r.read_u32();
            float v = r.read_float();
            ns.production_by_good[k] = v;
        }
        uint32_t cons_count = r.read_u32();
        for (uint32_t j = 0; j < cons_count; ++j) {
            uint32_t k = r.read_u32();
            float v = r.read_float();
            ns.consumption_by_good[k] = v;
        }
        out_state.lod1_national_stats[nid] = ns;
    }

    // Route table
    uint32_t rt_count = r.read_u32();
    out_state.province_route_table.clear();
    for (uint32_t i = 0; i < rt_count; ++i) {
        uint32_t from = r.read_u32();
        uint32_t to = r.read_u32();
        std::array<RouteProfile, 5> routes{};
        for (auto& rp : routes) {
            rp.distance_km = r.read_float();
            rp.route_terrain_roughness = r.read_float();
            rp.min_infrastructure = r.read_float();
            rp.hop_count = r.read_u8();
            rp.requires_sea_leg = r.read_bool();
            rp.requires_rail = r.read_bool();
            rp.concealment_bonus = r.read_float();
            uint32_t path_len = r.read_u32();
            rp.province_path.resize(path_len);
            for (uint32_t j = 0; j < path_len; ++j)
                rp.province_path[j] = r.read_u32();
        }
        out_state.province_route_table[{from, to}] = routes;
    }

    // --- v6: currencies, facilities, technology ---
    uint32_t cur_count = r.read_u32();
    out_state.currencies.clear();
    out_state.currencies.reserve(cur_count);
    for (uint32_t i = 0; i < cur_count; ++i)
        out_state.currencies.push_back(read_currency_record(r));

    uint32_t fac_count = r.read_u32();
    out_state.facilities.clear();
    out_state.facilities.reserve(fac_count);
    for (uint32_t i = 0; i < fac_count; ++i)
        out_state.facilities.push_back(read_facility(r, schema_ver));

    read_global_technology_state(r, out_state.technology, schema_ver);

    // v22: the world's physical hazard settings. Older saves default to Earth.
    if (schema_ver >= 22u) {
        out_state.hazard_settings.gravity_g = r.read_float();
        out_state.hazard_settings.disease = r.read_float();
        out_state.hazard_settings.predators = r.read_float();
        out_state.hazard_settings.radiation = r.read_float();
        out_state.hazard_settings.seasonality = r.read_float();
        out_state.hazard_settings.geology = r.read_float();
        out_state.hazard_settings.atmosphere = r.read_float();
    }

    // --- v7: module-private state section ---
    // Build a name → module lookup for O(1) dispatch. Modules in the save
    // but absent from `modules` are skipped (forward compatibility). A
    // module's deserialize_state returning false aborts the load.
    {
        uint32_t block_count = r.read_u32();
        std::unordered_map<std::string, ITickModule*> by_name;
        by_name.reserve(modules.size());
        for (ITickModule* mod : modules) {
            if (mod)
                by_name[std::string(mod->name())] = mod;
        }
        for (uint32_t i = 0; i < block_count; ++i) {
            std::string mname = r.read_string();
            uint32_t psize = r.read_u32();
            if (r.has_error())
                return RestoreResult::io_error;
            // psize is an untrusted u32 from the save. A block can never be
            // larger than what is left of the decompressed buffer, so check
            // before allocating — otherwise a corrupt length reaches a ~4 GiB
            // allocation and the read below just spins on read_u8() errors.
            if (static_cast<size_t>(psize) > r.remaining()) {
                std::fprintf(stderr,
                             "[persistence] load rejected: module-state block '%s' declares %u "
                             "bytes but only %zu remain in the save\n",
                             mname.c_str(), psize, r.remaining());
                return RestoreResult::io_error;
            }
            std::vector<uint8_t> payload(psize);
            for (uint32_t j = 0; j < psize; ++j)
                payload[j] = r.read_u8();
            if (r.has_error())
                return RestoreResult::io_error;
            auto it = by_name.find(mname);
            if (it != by_name.end()) {
                if (!it->second->deserialize_state(payload.data(), payload.size()))
                    return RestoreResult::io_error;
            }
        }
    }

    // --- v8: pending_random_event_triggers ---
    // v7 saves omit this section: leave the queue empty (no cross-tick
    // triggers in flight at save time). v8+ saves carry the queue.
    out_state.pending_random_event_triggers.clear();
    if (schema_ver >= 8u) {
        uint32_t trig_count = r.read_u32();
        out_state.pending_random_event_triggers.reserve(trig_count);
        for (uint32_t i = 0; i < trig_count; ++i) {
            RandomEventTriggerDelta t{};
            t.template_key = r.read_string();
            t.province_id = r.read_u32();
            t.severity = r.read_float();
            out_state.pending_random_event_triggers.push_back(std::move(t));
        }
    }

    // --- v9: pending_transactions (real-estate Phase 2/4) ---
    // v7/v8 saves omit this section: leave the queue empty (no in-flight
    // property transactions at save time). v9 saves carry the queue.
    // v10 saves carry the queue with extended Phase 4 payment fields;
    // v9 saves load with the cash defaults.
    out_state.pending_transactions.clear();
    if (schema_ver >= 9u) {
        uint32_t tx_count = r.read_u32();
        out_state.pending_transactions.reserve(tx_count);
        for (uint32_t i = 0; i < tx_count; ++i) {
            PendingTransaction t{};
            t.id = r.read_u32();
            t.property_id = r.read_u32();
            t.buyer_id = r.read_u32();
            t.seller_id = r.read_u32();
            t.offer_price = r.read_float();
            t.offered_tick = r.read_u32();
            t.close_tick = r.read_u32();
            t.stage = static_cast<PendingTxStage>(r.read_u8());
            if (schema_ver >= 10u) {
                t.payment_method = static_cast<PaymentMethod>(r.read_u8());
                t.down_payment_fraction = r.read_float();
                t.interest_rate = r.read_float();
                t.loan_maturity_ticks = r.read_u32();
            } else {
                t.payment_method = PaymentMethod::cash;
                t.down_payment_fraction = 1.0f;
                t.interest_rate = 0.0f;
                t.loan_maturity_ticks = 0u;
            }
            out_state.pending_transactions.push_back(t);
        }
    }

    // pending_legal_case_seeds is documented as "must be empty at save
    // time" (consumer drains within the same tick as the producer).
    // Defensively reset on load.
    out_state.pending_legal_case_seeds.clear();

    // pending_racket_seeds follows the same same-tick contract
    // (criminal_operations Tier 7 emits, protection_rackets Tier 8 drains).
    // Defensively reset on load.
    out_state.pending_racket_seeds.clear();

    // pending_laundering_seeds: criminal_operations Tier 7 emits,
    // money_laundering Tier 9 drains the same tick. Defensively reset on load.
    out_state.pending_laundering_seeds.clear();

    // pending_informant_countermeasures: player_actions Tier 0 emits,
    // informant_system Tier 9 drains the same tick. Defensively reset on load.
    out_state.pending_informant_countermeasures.clear();

    // pending_property_transactions follows the same same-tick consumer
    // contract (player_actions emits at Tier 0, real_estate drains at
    // Tier 4 within the same tick). Defensively reset on load.
    out_state.pending_property_transactions.clear();

    // pending_loan_requests also same-tick (real_estate emits at Tier 4
    // settlement, banking drains at Tier 5). Defensively reset on load.
    out_state.pending_loan_requests.clear();

    // --- v11: pending_property_foreclosures (cross-tick, persisted) ---
    out_state.pending_property_foreclosures.clear();
    if (schema_ver >= 11u) {
        uint32_t fc_count = r.read_u32();
        out_state.pending_property_foreclosures.reserve(fc_count);
        for (uint32_t i = 0; i < fc_count; ++i) {
            PropertyForeclosureRequest f{};
            f.loan_id = r.read_u32();
            f.property_id = r.read_u32();
            f.borrower_id = r.read_u32();
            f.lender_id = r.read_u32();
            out_state.pending_property_foreclosures.push_back(f);
        }
    }

    // --- v12: active_auctions (Phase 6, persisted) ---
    out_state.active_auctions.clear();
    if (schema_ver >= 12u) {
        uint32_t auction_count = r.read_u32();
        out_state.active_auctions.reserve(auction_count);
        for (uint32_t i = 0; i < auction_count; ++i) {
            ActiveAuction a{};
            a.id = r.read_u32();
            a.asset_id = r.read_u32();
            a.consigner_id = r.read_u32();
            a.reserve_price = r.read_float();
            a.opened_tick = r.read_u32();
            a.closes_tick = r.read_u32();
            a.status = static_cast<AuctionStatus>(r.read_u8());
            a.current_high_bidder_id = r.read_u32();
            a.current_high_bid = r.read_float();
            uint32_t bid_count = r.read_u32();
            a.bids.reserve(bid_count);
            for (uint32_t j = 0; j < bid_count; ++j) {
                AuctionBid b{};
                b.bidder_id = r.read_u32();
                b.bid_amount = r.read_float();
                b.placed_tick = r.read_u32();
                a.bids.push_back(b);
            }
            out_state.active_auctions.push_back(std::move(a));
        }
    }

    // --- v13: pending_business_acquisitions (Phase 10, persisted) ---
    out_state.pending_business_acquisitions.clear();
    if (schema_ver >= 13u) {
        uint32_t acq_count = r.read_u32();
        out_state.pending_business_acquisitions.reserve(acq_count);
        for (uint32_t i = 0; i < acq_count; ++i) {
            PendingBusinessAcquisition a{};
            a.id = r.read_u32();
            a.business_id = r.read_u32();
            a.buyer_id = r.read_u32();
            a.seller_id = r.read_u32();
            a.price = r.read_float();
            a.offered_tick = r.read_u32();
            a.close_tick = r.read_u32();
            a.stage = static_cast<PendingTxStage>(r.read_u8());
            a.payment_method = static_cast<PaymentMethod>(r.read_u8());
            a.down_payment_fraction = r.read_float();
            a.interest_rate = r.read_float();
            a.loan_maturity_ticks = r.read_u32();
            out_state.pending_business_acquisitions.push_back(a);
        }
    }

    // --- v14: construction_contracts (Phase 11, persisted) ---
    out_state.construction_contracts.clear();
    if (schema_ver >= 14u) {
        uint32_t cc_count = r.read_u32();
        out_state.construction_contracts.reserve(cc_count);
        for (uint32_t i = 0; i < cc_count; ++i) {
            ConstructionContract c{};
            c.id = r.read_u32();
            c.client_id = r.read_u32();
            c.property_id = r.read_u32();
            c.facility_type_key = r.read_string();
            c.recipe_id = r.read_string();
            uint32_t bid_count = r.read_u32();
            c.bids.reserve(bid_count);
            for (uint32_t j = 0; j < bid_count; ++j) {
                ConstructionBid b{};
                b.contractor_business_id = r.read_u32();
                b.bid_amount = r.read_float();
                b.completion_ticks = r.read_u32();
                c.bids.push_back(b);
            }
            c.awarded_bid_index = r.read_u32();
            c.stage = static_cast<ContractStage>(r.read_u8());
            c.bidding_deadline_tick = r.read_u32();
            c.expected_completion_tick = r.read_u32();
            out_state.construction_contracts.push_back(std::move(c));
        }
    }

    // --- v37: pending_scene_card_seeds ---
    // Pre-v37 saves omit the section: the queue loads empty, which is what a
    // pre-v37 world had anyway (the channel did not exist).
    out_state.pending_scene_card_seeds.clear();
    if (schema_ver >= 37u) {
        uint32_t seed_count = r.read_u32();
        out_state.pending_scene_card_seeds.reserve(seed_count);
        for (uint32_t i = 0; i < seed_count; ++i) {
            SceneCardSeedDelta seed{};
            seed.card_key = r.read_string();
            seed.npc_id = r.read_u32();
            uint32_t param_count = r.read_u32();
            seed.params.reserve(param_count);
            for (uint32_t j = 0; j < param_count; ++j) {
                std::string key = r.read_string();
                std::string value = r.read_string();
                seed.params.emplace_back(std::move(key), std::move(value));
            }
            out_state.pending_scene_card_seeds.push_back(std::move(seed));
        }
    }

    // pending_construction_requests / _awards same-tick. Reset on load.
    out_state.pending_construction_requests.clear();
    out_state.pending_construction_awards.clear();

    // pending_auction_bid_requests same-tick (player_actions emits,
    // real_estate drains). Defensively reset on load.
    out_state.pending_auction_bid_requests.clear();

    // pending_zoning_requests same-tick (player_actions emits,
    // real_estate drains). Defensively reset on load.
    out_state.pending_zoning_requests.clear();

    // pending_subdivision_requests same-tick. Defensively reset on load.
    out_state.pending_subdivision_requests.clear();

    // pending_business_acquisition_requests same-tick. Defensively reset.
    out_state.pending_business_acquisition_requests.clear();

    // CrossProvinceDeltaBuffer is always empty at save/load time
    out_state.cross_province_delta_buffer.entries.clear();

    if (r.has_error())
        return RestoreResult::io_error;

    // Computed indices are not serialized; rebuild from significant_npcs.
    rebuild_npc_indices(out_state);

    return RestoreResult::success;
}

// ═════════════════════════════════════════════════════════════════════════════
// execute — tick-time autosave check
// ═════════════════════════════════════════════════════════════════════════════

void PersistenceModule::execute(const WorldState& state, DeltaBuffer& /*delta*/) {
    if (is_snapshot_tick(state.current_tick)) {
        // In full implementation: serialize(state) to background thread,
        // write to disk, generate SnapshotSummary companion file.
        // For now, snapshot serialization is invoked externally by the game loop.
    }
}

}  // namespace econlife
