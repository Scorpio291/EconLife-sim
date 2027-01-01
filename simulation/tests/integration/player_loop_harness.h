#pragma once

// Shared harness for player-loop integration tests — the player-facing
// counterpart to emergence_harness.h.
//
// The emergence suite proves the WORLD behaves: loops close, conditions move,
// civilisations rise and fall. Nothing proved that a PLAYER could participate
// in it. That gap is why a year-long run in which the player earned nothing,
// aged not at all and accumulated unreadable cards passed every one of ~1,600
// tests: they assert that modules work in isolation.
//
// This harness boots a V1-scale generated world, drives a scripted player
// through the real base-game tick orchestrator, and records what a human would
// actually notice — money, time, the state of their business, what the world
// put in front of them and whether they could answer it.
//
// Used by player_loop_observe.cpp (dumps the trace) and player_loop_test.cpp
// (asserts the MVP ratchets).

#include <algorithm>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "core/config/package_config.h"
#include "core/tick/thread_pool.h"
#include "core/tick/tick_orchestrator.h"
#include "core/world_gen/world_generator.h"
#include "core/world_state/player.h"
#include "core/world_state/player_action_queue.h"
#include "core/world_state/world_state.h"
#include "modules/game_bootstrap.h"
#include "modules/register_base_game_modules.h"

namespace econlife::player_loop {

// Locate a packages/base_game subdirectory from wherever the test binary runs.
inline std::string find_package_dir(const char* leaf) {
    namespace fs = std::filesystem;
    static const char* prefixes[] = {"", "../", "../../", "../../../"};
    for (const auto* p : prefixes) {
        const fs::path candidate = fs::path(std::string(p) + "packages/base_game") / leaf;
        if (fs::exists(candidate) && fs::is_directory(candidate))
            return fs::canonical(candidate).string();
    }
    return "";
}

inline std::string find_goods_dir() {
    return find_package_dir("goods");
}

// The session a real player gets: create_game_session() from
// modules/game_bootstrap.h, the call econlife_cli makes, under the strict policy
// (every catalogue and package JSON must load; a world without facilities fails
// before tick 1). Only seed and sizes differ from the game.
inline std::unique_ptr<GameSession> make_session(uint64_t seed, uint32_t npcs, uint32_t provinces) {
    GameSetup setup{};
    setup.seed = seed;
    setup.npc_count = npcs;
    setup.province_count = provinces;
    setup.policy = ContentPolicy::strict;
    return create_game_session(setup);
}

// ---------------------------------------------------------------------------
// What a human would notice, sampled each tick.
// ---------------------------------------------------------------------------
struct PlayerSnapshot {
    uint32_t tick = 0;

    // Money and the character themselves.
    float wealth = 0.0f;
    float age = 0.0f;
    float health = 0.0f;
    float exhaustion = 0.0f;
    float rep_business = 0.0f, rep_political = 0.0f, rep_social = 0.0f, rep_street = 0.0f;
    float max_skill = 0.0f;
    std::size_t skills_exercised = 0;  // skills with level > 0

    // The business they run.
    std::size_t owned_businesses = 0;
    double owned_revenue_per_tick = 0.0;
    double owned_cost_per_tick = 0.0;
    double owned_cash = 0.0;
    std::size_t owned_facilities = 0;
    uint32_t owned_workers = 0;
    uint32_t owned_worker_capacity = 0;

    // What the world put in front of them.
    std::size_t pending_cards = 0;
    std::size_t calendar_entries = 0;
    std::size_t evidence_awareness = 0;
    std::size_t obligations = 0;
};

// ---------------------------------------------------------------------------
// Whole-run telemetry. A ratchet that fails should say WHY, not just fail, so
// the run records the shape of the play session and not only its endpoints.
// ---------------------------------------------------------------------------
struct PlayerRun {
    std::vector<PlayerSnapshot> series;

    // Scene-card flow across the whole run.
    std::size_t cards_created = 0;       // distinct card ids ever seen
    std::size_t cards_resolved = 0;      // cards the player (or a default) answered
    std::size_t cards_retired = 0;       // cards that left the queue
    std::size_t cards_unanswerable = 0;  // cards with no choices — must stay 0
    std::size_t cards_with_zero_id = 0;  // unaddressable — must stay 0
    std::size_t max_pending_cards = 0;

    // Calendar provenance: entries the player did not put there themselves.
    std::size_t calendar_entries_created = 0;
    std::size_t calendar_entries_world_created = 0;

    // The world around the player at the end of the run, so a harness result
    // can be compared against a CLI run of the same seed and size — if they
    // disagree, the harness is not playing the game the player plays.
    std::size_t world_businesses = 0;
    std::size_t world_facilities = 0;
    std::size_t world_npcs = 0;
    double avg_npc_capital = 0.0;

    // How the two kinds of firm are faring. A business with a facility earns
    // through production (recipe, inputs, market price); one without earns
    // through the abstract revenue_per_tick the model carries for services and
    // trade. If the facility-based firms all fall to zero, the player cannot
    // buy a producing business at all.
    std::size_t firms_with_facility = 0;
    std::size_t firms_with_facility_earning = 0;
    std::size_t firms_without_facility = 0;
    std::size_t firms_without_facility_earning = 0;

    const PlayerSnapshot& first() const { return series.front(); }
    const PlayerSnapshot& last() const { return series.back(); }
};

inline PlayerSnapshot capture(const WorldState& w) {
    PlayerSnapshot s{};
    s.tick = w.current_tick;
    if (!w.player)
        return s;
    const PlayerCharacter& p = *w.player;

    s.wealth = p.wealth;
    s.age = p.age;
    s.health = p.health.current_health;
    s.exhaustion = p.health.exhaustion_accumulator;
    s.rep_business = p.reputation.public_business;
    s.rep_political = p.reputation.public_political;
    s.rep_social = p.reputation.public_social;
    s.rep_street = p.reputation.street;
    for (const auto& sk : p.skills) {
        if (sk.level > 0.0f)
            ++s.skills_exercised;
        s.max_skill = std::max(s.max_skill, sk.level);
    }

    std::set<uint32_t> owned_ids;
    for (const auto& biz : w.npc_businesses) {
        if (biz.owner_id != p.id)
            continue;
        ++s.owned_businesses;
        owned_ids.insert(biz.id);
        s.owned_revenue_per_tick += static_cast<double>(biz.revenue_per_tick);
        s.owned_cost_per_tick += static_cast<double>(biz.cost_per_tick);
        s.owned_cash += static_cast<double>(biz.cash);
    }
    for (const auto& f : w.facilities) {
        if (owned_ids.count(f.business_id) != 0) {
            ++s.owned_facilities;
            s.owned_workers += f.worker_count;
            s.owned_worker_capacity += f.max_workers;
        }
    }

    s.pending_cards = w.pending_scene_cards.size();
    s.calendar_entries = w.calendar.size();
    s.evidence_awareness = p.evidence_awareness_map.size();
    s.obligations = p.obligation_node_ids.size();
    return s;
}

// A script may enqueue player actions on any tick. It is called BEFORE the
// tick executes, with the world as the player would see it.
using ActionScript = std::function<void(WorldState&, uint32_t /*tick*/)>;

struct RunConfig {
    uint64_t seed = 42;
    uint32_t npc_count = 500;
    uint32_t province_count = 6;
    uint32_t ticks = 365;
    ActionScript script{};
    // Answer every answerable card with its first choice, the tick after it
    // appears. A real player clears their queue; without this the run cannot
    // tell "cards are resolvable" from "cards are never touched".
    bool auto_answer_cards = true;
};

// ---------------------------------------------------------------------------
// run — drive a scripted player through the real orchestrator.
// ---------------------------------------------------------------------------
inline PlayerRun run(const RunConfig& cfg) {
    std::unique_ptr<GameSession> session =
        make_session(cfg.seed, cfg.npc_count, cfg.province_count);
    WorldState& world = session->world;
    TickOrchestrator& orch = session->orchestrator;
    ThreadPool pool(1);

    PlayerRun out;
    out.series.reserve(cfg.ticks + 1);
    out.series.push_back(capture(world));

    std::set<uint32_t> ever_seen;         // card ids that have existed
    std::set<uint32_t> ever_resolved;     // card ids observed with a choice recorded
    std::set<uint32_t> live;              // card ids in the queue last tick
    std::set<uint32_t> calendar_ever;     // calendar entry ids that have existed
    std::set<uint32_t> player_scheduled;  // entries the script asked for

    for (uint32_t t = 0; t < cfg.ticks; ++t) {
        if (cfg.script)
            cfg.script(world, world.current_tick);

        if (cfg.auto_answer_cards && world.player) {
            for (const auto& card : world.pending_scene_cards) {
                if (card.chosen_choice_id != 0 || card.choices.empty())
                    continue;
                enqueue_player_action(world, PlayerActionType::scene_card_choice,
                                      SceneCardChoiceAction{card.id, card.choices.front().id});
            }
        }

        orch.execute_tick(world, pool);

        // Card accounting. Ids are monotonic and never reused, so set
        // membership is a sound way to count the flow.
        std::set<uint32_t> now;
        for (const auto& card : world.pending_scene_cards) {
            now.insert(card.id);
            ever_seen.insert(card.id);
            if (card.id == 0)
                ++out.cards_with_zero_id;
            if (card.choices.empty())
                ++out.cards_unanswerable;
            if (card.chosen_choice_id != 0)
                ever_resolved.insert(card.id);
        }
        for (uint32_t id : live) {
            if (now.count(id) == 0)
                ++out.cards_retired;
        }
        live = std::move(now);
        out.max_pending_cards = std::max(out.max_pending_cards, world.pending_scene_cards.size());

        for (const auto& e : world.calendar) {
            if (calendar_ever.insert(e.id).second)
                ++out.calendar_entries_created;
        }

        out.series.push_back(capture(world));
    }

    out.world_businesses = world.npc_businesses.size();
    out.world_facilities = world.facilities.size();
    out.world_npcs = world.significant_npcs.size();
    if (!world.significant_npcs.empty()) {
        double total = 0.0;
        for (const auto& npc : world.significant_npcs)
            total += static_cast<double>(npc.capital);
        out.avg_npc_capital = total / static_cast<double>(world.significant_npcs.size());
    }

    {
        std::set<uint32_t> has_facility;
        for (const auto& f : world.facilities)
            has_facility.insert(f.business_id);
        for (const auto& biz : world.npc_businesses) {
            const bool facility = has_facility.count(biz.id) != 0;
            const bool earning = biz.revenue_per_tick > 0.0f;
            if (facility) {
                ++out.firms_with_facility;
                if (earning)
                    ++out.firms_with_facility_earning;
            } else {
                ++out.firms_without_facility;
                if (earning)
                    ++out.firms_without_facility_earning;
            }
        }
    }

    out.cards_created = ever_seen.size();
    out.cards_resolved = ever_resolved.size();
    // Provenance is decided by the caller marking its own scheduling; by
    // default every entry that exists came from the world, because the
    // scripted player here never schedules anything.
    out.calendar_entries_world_created = out.calendar_entries_created;
    return out;
}

// ---------------------------------------------------------------------------
// affordable_going_concern — the firm the scripted player would buy, or null.
//
// The single definition of "there is a business for sale here": local, legal,
// trading, and within the player's cash. Both the purchase script and the
// choice of world use it, so they cannot disagree.
// ---------------------------------------------------------------------------
inline const NPCBusiness* affordable_going_concern(const WorldState& w,
                                                   float offer_multiple = 7.0f) {
    if (!w.player)
        return nullptr;
    const NPCBusiness* best = nullptr;
    float best_price = 0.0f;
    for (const auto& biz : w.npc_businesses) {
        if (biz.owner_id == w.player->id)
            continue;
        if (biz.province_id != w.player->current_province_id)
            continue;
        if (biz.revenue_per_tick <= 0.0f)
            continue;
        if (biz.criminal_sector)
            continue;  // the MVP career path is the legitimate one
        const float price = biz.revenue_per_tick * 30.0f * offer_multiple;
        if (price > w.player->wealth)
            continue;  // cash purchase only, so the loop is not confounded
                       // by debt service
        if (best == nullptr || price < best_price) {
            best = &biz;
            best_price = price;
        }
    }
    return best;
}

// Unfilled stations across a firm's plants: the room it has to grow by hiring.
inline uint32_t free_stations(const WorldState& w, const NPCBusiness& biz) {
    uint32_t free = 0;
    for (const auto& f : w.facilities) {
        if (f.business_id == biz.id && f.max_workers > f.worker_count)
            free += f.max_workers - f.worker_count;
    }
    return free;
}

// Does world `seed` have a business the player could buy at `at_tick`? With
// `needs_free_stations`, the one they would buy must also be short-staffed.
inline bool has_business_for_sale(uint64_t seed, uint32_t npcs, uint32_t provinces,
                                  uint32_t at_tick, bool needs_free_stations = false) {
    std::unique_ptr<GameSession> session = make_session(seed, npcs, provinces);
    ThreadPool pool(1);
    for (uint32_t t = 0; t < at_tick; ++t)
        session->orchestrator.execute_tick(session->world, pool);
    const NPCBusiness* firm = affordable_going_concern(session->world);
    return firm != nullptr && (!needs_free_stations || free_stations(session->world, *firm) > 0);
}

// ---------------------------------------------------------------------------
// first_world_with_business_for_sale — the world the business career plays in.
//
// The career ratchets test what happens AFTER a purchase, so their stated
// precondition is that something is for sale. About half of all generated
// worlds do not meet it (measured over seeds 1-60: 28 worlds before the
// per-stage random streams, 33 after), so naming one seed only tests whether
// that seed happens to qualify, and any change to generation re-rolls it.
// The rule is therefore stated instead: seeds are tried in order and the first
// that meets the precondition is used. It looks only at the purchase, never at
// how the career turns out. How often worlds fail the precondition is a finding
// of its own, held by a separate ratchet in player_loop_test.cpp.
//
// Returns 0 when no seed in the range qualifies.
// ---------------------------------------------------------------------------
inline uint64_t first_world_with_business_for_sale(uint64_t from_seed, uint64_t max_tries,
                                                   uint32_t npcs, uint32_t provinces,
                                                   uint32_t at_tick,
                                                   bool needs_free_stations = false) {
    for (uint64_t seed = from_seed; seed < from_seed + max_tries; ++seed) {
        if (has_business_for_sale(seed, npcs, provinces, at_tick, needs_free_stations))
            return seed;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Convenience: the standard MVP play session. The player buys the cheapest
// going concern in their province that they can pay cash for, then runs it.
//
// On WHEN to buy. Firms are generated at tick 0 with revenue on the books, and
// the production layer then works out which of them can actually source their
// inputs — most facility-based firms fall idle over the first weeks, because
// the supply chain has not bootstrapped around them. A player who buys on day
// two is buying a set of opening figures, and a good chance of a firm that
// stops trading a month later. By the end of the first season the survivors
// are visibly trading and keep trading, so that is when the standard session
// buys. It is also what a person would do.
//
// (That most facility firms sit idle is a world-economy finding, recorded in
// the run telemetry as firms_with_facility vs firms_with_facility_earning. It
// is not the player's problem to solve and not this milestone's to fix.)
// ---------------------------------------------------------------------------
inline ActionScript buy_a_business_at_tick(uint32_t at_tick, float offer_multiple = 7.0f) {
    return [at_tick, offer_multiple](WorldState& w, uint32_t tick) {
        if (tick != at_tick || !w.player)
            return;
        const NPCBusiness* best = affordable_going_concern(w, offer_multiple);
        if (best == nullptr)
            return;
        AcquireBusinessAction a{};
        a.business_id = best->id;
        a.offer_multiple = offer_multiple;
        a.payment_method = PaymentMethod::cash;
        a.down_payment_fraction = 1.0f;
        enqueue_player_action(w, PlayerActionType::acquire_business, a);
    };
}

}  // namespace econlife::player_loop
