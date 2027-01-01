// EconLife CLI — standalone executable for live simulation.
// Creates a world using WorldGenerator (data-driven from CSV goods catalog),
// registers all 43 base game modules, and runs the full tick loop with
// per-tick metric output.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/config/package_config.h"
#include "core/tick/thread_pool.h"
#include "core/tick/tick_orchestrator.h"
#include "core/world_gen/planet_region.h"
#include "core/world_gen/world_generator.h"
#include "core/world_state/player.h"
#include "core/world_state/player_action_queue.h"
#include "core/world_state/world_state.h"
#include "interactive_json.h"
#include "modules/game_bootstrap.h"
#include "modules/persistence/persistence_module.h"
#include "modules/persistence/save_file.h"
#include "modules/register_base_game_modules.h"
#include "worldgen/generator.h"

using namespace econlife;

// Parsed player action scheduled at a specific tick.
struct ScheduledAction {
    uint32_t tick;
    PlayerActionType type;
    PlayerActionPayload payload;
};

struct CliArgs {
    uint64_t seed = 42;
    uint32_t npc_count = 2000;
    uint32_t province_count = 6;
    uint32_t ticks = 365;
    uint32_t threads = 1;
    uint32_t report_every = 30;  // print metrics every N ticks
    uint8_t max_good_tier = 1;   // tier 0-1 at game start
    bool verbose = false;
    bool interactive = false;  // JSON-line IPC mode for UI bridge
    bool new_planet = false;   // play on a planet made from the seed
    std::string planet_dir;    // play on this planet from the worldgen tool
    std::optional<std::pair<double, double>> planet_start;  // latitude, longitude
    bool use_test_world = false;                            // fallback to test_world_factory
    std::string goods_dir;                                  // path to goods CSVs
    std::string config_dir;          // optional override for config JSON directory
    std::string save_dir = "saves";  // where autosaves and explicit saves live
    std::string load_path;           // start from this save instead of generating
    // -1 = unset (interactive play defaults to the snapshot interval);
    // 0 = explicitly off; > 0 = ticks between rolling autosaves.
    int64_t autosave_every = -1;
    std::vector<ScheduledAction> scheduled_actions;
};

static void print_usage(const char* prog) {
    std::printf("Usage: %s [options]\n", prog);
    std::printf("  --seed N          World seed (default: 42)\n");
    std::printf("  --new-planet      Play on a whole new planet made from the seed\n");
    std::printf("  --planet DIR      Play on a planet saved by the worldgen tool (resolution 4)\n");
    std::printf(
        "  --start LAT,LNG   Where on the planet (default: peopled and rich in resources)\n");
    std::printf("  --npcs N          NPC count (default: 2000)\n");
    std::printf("  --provinces N     Province count (default: 6)\n");
    std::printf("  --ticks N         Ticks to simulate (default: 365)\n");
    std::printf("  --threads N       Thread pool size (default: 1)\n");
    std::printf("  --report-every N  Print metrics every N ticks (default: 30)\n");
    std::printf("  --max-tier N      Max good tier at start (default: 1)\n");
    std::printf("  --goods-dir PATH  Path to goods CSV directory\n");
    std::printf("  --save-dir PATH   Directory for saves (default: saves)\n");
    std::printf("  --load PATH       Resume from a save instead of generating a world\n");
    std::printf("  --autosave N      Autosave every N ticks (0 = off; interactive default: 30)\n");
    std::printf("  --config-dir PATH Path to JSON config directory (default: auto-detect)\n");
    std::printf("  --test-world      Use minimal test world factory instead\n");
    std::printf("  --interactive     JSON-line IPC mode for UI bridge\n");
    std::printf("  --verbose         Print per-tick timing\n");
    std::printf("  --action SPEC     Schedule a player action (repeatable)\n");
    std::printf("                    Formats: travel:<province_id>@<tick>\n");
    std::printf("                             scene_card_choice:<card_id>:<choice_id>@<tick>\n");
    std::printf("                             calendar_commit:<entry_id>@<tick>\n");
    std::printf("  --help            Show this message\n");
}

// Parse an --action spec string like "travel:2@10" or "scene_card_choice:1:3@15".
// Returns true on success.
static bool parse_action_spec(const char* spec, ScheduledAction& out) {
    std::string s(spec);

    // Find @tick suffix.
    auto at_pos = s.rfind('@');
    if (at_pos == std::string::npos)
        return false;
    out.tick = static_cast<uint32_t>(std::strtoul(s.c_str() + at_pos + 1, nullptr, 10));
    s = s.substr(0, at_pos);

    if (s.rfind("travel:", 0) == 0) {
        uint32_t province = static_cast<uint32_t>(std::strtoul(s.c_str() + 7, nullptr, 10));
        out.type = PlayerActionType::travel;
        out.payload = TravelAction{province};
        return true;
    }
    if (s.rfind("scene_card_choice:", 0) == 0) {
        std::string params = s.substr(18);
        auto colon = params.find(':');
        if (colon == std::string::npos)
            return false;
        uint32_t card_id = static_cast<uint32_t>(std::strtoul(params.c_str(), nullptr, 10));
        uint32_t choice_id =
            static_cast<uint32_t>(std::strtoul(params.c_str() + colon + 1, nullptr, 10));
        out.type = PlayerActionType::scene_card_choice;
        out.payload = SceneCardChoiceAction{card_id, choice_id};
        return true;
    }
    if (s.rfind("calendar_commit:", 0) == 0) {
        uint32_t entry_id = static_cast<uint32_t>(std::strtoul(s.c_str() + 16, nullptr, 10));
        out.type = PlayerActionType::calendar_commit;
        out.payload = CalendarCommitAction{entry_id, true};
        return true;
    }
    return false;
}

static CliArgs parse_args(int argc, char* argv[]) {
    CliArgs args;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            std::exit(0);
        } else if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            args.seed = std::strtoull(argv[++i], nullptr, 10);
        } else if (std::strcmp(argv[i], "--new-planet") == 0) {
            args.new_planet = true;
        } else if (std::strcmp(argv[i], "--planet") == 0 && i + 1 < argc) {
            args.planet_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--start") == 0 && i + 1 < argc) {
            const char* const text = argv[++i];
            char* comma = nullptr;
            char* end = nullptr;
            const double lat = std::strtod(text, &comma);
            const double lng = *comma == ',' ? std::strtod(comma + 1, &end) : 0.0;
            if (comma == text || end == nullptr || end == comma + 1 || *end != '\0' ||
                !(std::abs(lat) <= 90.0) || !(std::abs(lng) <= 180.0)) {
                std::fprintf(stderr, "--start takes LAT,LNG in degrees, such as 48.5,-3\n");
                std::exit(2);
            }
            args.planet_start = {lat, lng};
        } else if (std::strcmp(argv[i], "--npcs") == 0 && i + 1 < argc) {
            args.npc_count = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--provinces") == 0 && i + 1 < argc) {
            args.province_count = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) {
            args.ticks = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
            args.threads = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--report-every") == 0 && i + 1 < argc) {
            args.report_every = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--max-tier") == 0 && i + 1 < argc) {
            args.max_good_tier = static_cast<uint8_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--goods-dir") == 0 && i + 1 < argc) {
            args.goods_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--config-dir") == 0 && i + 1 < argc) {
            args.config_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--save-dir") == 0 && i + 1 < argc) {
            args.save_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--load") == 0 && i + 1 < argc) {
            args.load_path = argv[++i];
        } else if (std::strcmp(argv[i], "--autosave") == 0 && i + 1 < argc) {
            args.autosave_every = std::strtoll(argv[++i], nullptr, 10);
        } else if (std::strcmp(argv[i], "--test-world") == 0) {
            args.use_test_world = true;
        } else if (std::strcmp(argv[i], "--interactive") == 0) {
            args.interactive = true;
        } else if (std::strcmp(argv[i], "--verbose") == 0) {
            args.verbose = true;
        } else if (std::strcmp(argv[i], "--action") == 0 && i + 1 < argc) {
            ScheduledAction sa{};
            if (parse_action_spec(argv[++i], sa)) {
                args.scheduled_actions.push_back(sa);
            } else {
                std::printf("Warning: could not parse --action '%s', skipping.\n", argv[i]);
            }
        }
    }
    return args;
}

static void print_header() {
    std::printf("%-6s | %-10s | %-10s | %-10s | %-10s | %-10s | %-10s | %-10s\n", "Tick",
                "AvgCapital", "AvgPrice", "Stability", "Crime", "Grievance", "Cohesion", "BizCash");
    std::printf(
        "-------+------------+------------+------------+------------+------------+------------+----"
        "-------\n");
}

static void print_metrics(const WorldState& world) {
    float avg_capital = compute_avg_npc_capital(world);
    float avg_price = compute_avg_spot_price(world);

    // Province 0 metrics (representative)
    float stability = 0.0f, crime = 0.0f, grievance = 0.0f, cohesion = 0.0f;
    if (!world.provinces.empty()) {
        stability = world.provinces[0].conditions.stability_score;
        crime = world.provinces[0].cohort_stats->crime_rate;
        grievance = world.provinces[0].community.grievance_level;
        cohesion = world.provinces[0].community.cohesion;
    }

    // Average business cash
    float total_biz_cash = 0.0f;
    for (const auto& biz : world.npc_businesses) {
        total_biz_cash += biz.cash;
    }
    float avg_biz_cash = world.npc_businesses.empty()
                             ? 0.0f
                             : total_biz_cash / static_cast<float>(world.npc_businesses.size());

    std::printf("%-6u | %10.1f | %10.2f | %10.3f | %10.3f | %10.3f | %10.3f | %10.1f\n",
                world.current_tick, static_cast<double>(avg_capital),
                static_cast<double>(avg_price), static_cast<double>(stability),
                static_cast<double>(crime), static_cast<double>(grievance),
                static_cast<double>(cohesion), static_cast<double>(avg_biz_cash));
}

static bool check_nan_contamination(const WorldState& world) {
    for (const auto& npc : world.significant_npcs) {
        if (std::isnan(npc.capital))
            return true;
        for (float w : npc.motivations.weights) {
            if (std::isnan(w))
                return true;
        }
    }
    for (const auto& m : world.regional_markets) {
        if (std::isnan(m.spot_price) || std::isnan(m.supply))
            return true;
    }
    for (const auto& p : world.provinces) {
        if (std::isnan(p.conditions.stability_score) || std::isnan(p.cohort_stats->crime_rate))
            return true;
    }
    return false;
}

int main(int argc, char* argv[]) {
    CliArgs args = parse_args(argc, argv);

    // In interactive mode, all diagnostics go to stderr so stdout is clean JSON.
    FILE* diag = args.interactive ? stderr : stdout;

    std::fprintf(diag, "EconLife CLI — seed=%llu, npcs=%u, provinces=%u, ticks=%u, threads=%u\n",
                 static_cast<unsigned long long>(args.seed), args.npc_count, args.province_count,
                 args.ticks, args.threads);

    // 1-3. World, package config and module registration through the shared
    // bootstrap (modules/game_bootstrap.h) — the same path every behavioural
    // integration test uses. Lenient policy: missing content keeps the CLI's
    // historical fallbacks, and the report below says which were taken.
    GameSetup setup{};
    setup.seed = args.seed;
    setup.npc_count = args.npc_count;
    setup.province_count = args.province_count;
    setup.max_good_tier = args.max_good_tier;
    setup.goods_dir_override = args.goods_dir;
    setup.config_dir_override = args.config_dir;
    setup.policy = ContentPolicy::lenient;
    std::unique_ptr<GameSession> session;
    try {
        if (args.new_planet && !args.planet_dir.empty())
            throw std::invalid_argument("--new-planet and --planet exclude each other");
        if (args.planet_start && !args.new_planet && args.planet_dir.empty())
            throw std::invalid_argument("--start needs --new-planet or --planet");
        if (args.new_planet) {
            worldgen::WorldSpec spec;
            spec.seed = args.seed;
            spec.base_resolution = static_cast<int>(kPlanetResolution);
            std::fprintf(diag, "Making a planet...\n");
            setup.planet = std::make_shared<const worldgen::WorldAtlas>(worldgen::generate(spec));
        } else if (!args.planet_dir.empty()) {
            setup.planet =
                std::make_shared<const worldgen::WorldAtlas>(worldgen::load_atlas(args.planet_dir));
        }
        setup.planet_start = args.planet_start;
        session = create_game_session(setup);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "No world: %s\n", e.what());
        return 1;
    }
    WorldState& world = session->world;
    TickOrchestrator& orchestrator = session->orchestrator;
    const BaseGamePaths& paths = session->report.paths;

    if (!paths.goods_dir.empty()) {
        std::fprintf(diag, "Goods directory: %s\n", paths.goods_dir.c_str());
    } else {
        std::fprintf(diag, "Goods directory: not found (using fallback goods)\n");
    }
    if (!paths.recipes_dir.empty()) {
        std::fprintf(diag, "Recipes directory: %s\n", paths.recipes_dir.c_str());
    }
    if (!paths.facility_types_csv.empty()) {
        std::fprintf(diag, "Facility types: %s\n", paths.facility_types_csv.c_str());
    }
    if (!paths.technology_dir.empty()) {
        std::fprintf(diag, "Technology data: %s\n", paths.technology_dir.c_str());
    }

    std::fprintf(diag,
                 "World generated: %zu provinces, %zu NPCs, %zu businesses, %zu markets, "
                 "%zu facilities, %zu recipes\n\n",
                 world.provinces.size(), world.significant_npcs.size(), world.npc_businesses.size(),
                 world.regional_markets.size(), world.facilities.size(),
                 world.loaded_recipes.size());

    if (!paths.config_dir.empty()) {
        std::fprintf(diag, "Config directory: %s\n", paths.config_dir.c_str());
    } else {
        std::fprintf(diag, "Config directory: not found (using spec defaults)\n");
    }
    std::fprintf(diag, "Scene card catalog: %s\n",
                 session->config.scene_cards.card_catalog_directory.empty()
                     ? "not found (cards will not be raised)"
                     : session->config.scene_cards.card_catalog_directory.c_str());
    std::fprintf(diag, "%s", format_bootstrap_report(session->report).c_str());

    std::fprintf(diag, "Registered %zu modules, topological sort OK.\n\n",
                 orchestrator.modules().size());

    // 3b. Resume from a save, if asked. This has to happen AFTER module
    // registration: module-private state is restored through the same module
    // list that wrote it.
    if (!args.load_path.empty()) {
        SaveResult lr = load_game(args.load_path, world, orchestrator);
        if (!lr.ok) {
            std::fprintf(stderr, "Load failed: %s\n", lr.error.c_str());
            return 1;
        }
        std::fprintf(diag, "Loaded %s (schema v%u, %zu bytes) at tick %u.\n", lr.path.c_str(),
                     lr.schema_version, lr.bytes, world.current_tick);
    }

    // 4. Create thread pool
    ThreadPool pool(args.threads);

    // Autosave cadence. Interactive play defaults to the module's own snapshot
    // interval so a session survives being closed without the player thinking
    // about it; batch runs stay off unless asked.
    const uint32_t autosave_every =
        (args.autosave_every >= 0) ? static_cast<uint32_t>(args.autosave_every)
                                   : (args.interactive ? PersistenceModule::SNAPSHOT_INTERVAL : 0u);
    const std::string autosave_file = autosave_path(args.save_dir);

    auto do_autosave = [&](const WorldState& w) {
        if (autosave_every == 0 || w.current_tick == 0)
            return;
        if (w.current_tick % autosave_every != 0)
            return;
        SaveResult sr = save_game(autosave_file, w, orchestrator);
        if (!sr.ok)
            std::fprintf(stderr, "Autosave failed: %s\n", sr.error.c_str());
    };

    // ── Interactive mode (JSON-line IPC for UI bridge) ──────────────────────
    if (args.interactive) {
        // Send diagnostics to stderr so stdout is clean JSON.
        std::fprintf(stderr, "Interactive mode — waiting for commands on stdin.\n");

        // Emit initial state.
        {
            nlohmann::json msg;
            msg["type"] = "state";
            msg["state"] = serialize_ui_state(world);
            std::cout << msg.dump() << '\n';
            std::cout.flush();
        }

        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty())
                continue;

            nlohmann::json cmd;
            try {
                cmd = nlohmann::json::parse(line);
            } catch (...) {
                nlohmann::json err;
                err["type"] = "error";
                err["message"] = "invalid JSON";
                std::cout << err.dump() << '\n';
                std::cout.flush();
                continue;
            }

            std::string cmdType = cmd.value("cmd", "");

            if (cmdType == "quit") {
                break;
            }

            if (cmdType == "action") {
                bool ok = parse_and_enqueue_action(cmd, world);
                nlohmann::json ack;
                ack["type"] = "ack";
                ack["success"] = ok;
                std::cout << ack.dump() << '\n';
                std::cout.flush();
                continue;
            }

            if (cmdType == "tick") {
                uint32_t count = std::max(1u, cmd.value("count", 1u));
                for (uint32_t i = 0; i < count; ++i) {
                    orchestrator.execute_tick(world, pool);

                    if (check_nan_contamination(world)) {
                        nlohmann::json err;
                        err["type"] = "error";
                        err["message"] =
                            "NaN contamination at tick " + std::to_string(world.current_tick);
                        std::cout << err.dump() << '\n';
                        std::cout.flush();
                        return 1;
                    }

                    do_autosave(world);

                    nlohmann::json msg;
                    msg["type"] = "state";
                    msg["state"] = serialize_ui_state(world);
                    std::cout << msg.dump() << '\n';
                    std::cout.flush();
                }
                continue;
            }

            if (cmdType == "save") {
                const std::string path =
                    cmd.contains("path") ? cmd["path"].get<std::string>() : autosave_file;
                SaveResult sr = save_game(path, world, orchestrator);
                nlohmann::json ack;
                ack["type"] = "ack";
                ack["success"] = sr.ok;
                ack["path"] = sr.path;
                if (!sr.ok)
                    ack["message"] = sr.error;
                else
                    ack["bytes"] = sr.bytes;
                std::cout << ack.dump() << '\n';
                std::cout.flush();
                continue;
            }

            if (cmdType == "load") {
                const std::string path =
                    cmd.contains("path") ? cmd["path"].get<std::string>() : autosave_file;
                SaveResult lr = load_game(path, world, orchestrator);
                nlohmann::json ack;
                ack["type"] = "ack";
                ack["success"] = lr.ok;
                ack["path"] = lr.path;
                if (!lr.ok) {
                    ack["message"] = lr.error;
                    std::cout << ack.dump() << '\n';
                    std::cout.flush();
                    continue;
                }
                std::cout << ack.dump() << '\n';
                // The world changed under the UI; send it the new one.
                nlohmann::json msg;
                msg["type"] = "state";
                msg["state"] = serialize_ui_state(world);
                std::cout << msg.dump() << '\n';
                std::cout.flush();
                continue;
            }

            // Unknown command.
            nlohmann::json err;
            err["type"] = "error";
            err["message"] = "unknown command: " + cmdType;
            std::cout << err.dump() << '\n';
            std::cout.flush();
        }

        return 0;
    }

    // 5. Build scheduled action index (tick -> actions)
    std::map<uint32_t, std::vector<ScheduledAction>> action_schedule;
    for (const auto& sa : args.scheduled_actions) {
        action_schedule[sa.tick].push_back(sa);
    }
    if (!args.scheduled_actions.empty()) {
        std::printf("Scheduled %zu player action(s).\n\n", args.scheduled_actions.size());
    }

    // 6. Run ticks
    print_header();
    print_metrics(world);  // tick 0 baseline

    auto wall_start = std::chrono::steady_clock::now();
    double total_tick_ms = 0.0;
    double max_tick_ms = 0.0;

    for (uint32_t t = 0; t < args.ticks; ++t) {
        // Enqueue any player actions scheduled for this tick.
        auto it = action_schedule.find(world.current_tick);
        if (it != action_schedule.end()) {
            for (const auto& sa : it->second) {
                enqueue_player_action(world, sa.type, sa.payload);
                if (args.verbose) {
                    std::printf("  [tick %u] enqueued player action type %u\n", world.current_tick,
                                static_cast<unsigned>(sa.type));
                }
            }
        }

        auto tick_start = std::chrono::steady_clock::now();
        orchestrator.execute_tick(world, pool);
        do_autosave(world);
        auto tick_end = std::chrono::steady_clock::now();

        double tick_ms = std::chrono::duration<double, std::milli>(tick_end - tick_start).count();
        total_tick_ms += tick_ms;
        if (tick_ms > max_tick_ms)
            max_tick_ms = tick_ms;

        if (args.verbose) {
            std::printf("  tick %u: %.2f ms\n", world.current_tick, tick_ms);
        }

        if (args.report_every > 0 && world.current_tick % args.report_every == 0) {
            print_metrics(world);
        }

        // NaN early abort
        if (check_nan_contamination(world)) {
            std::printf("\n*** NaN DETECTED at tick %u — aborting. ***\n", world.current_tick);
            return 1;
        }
    }

    auto wall_end = std::chrono::steady_clock::now();
    double wall_ms = std::chrono::duration<double, std::milli>(wall_end - wall_start).count();

    // Final report
    std::printf("\n--- Final state (tick %u) ---\n", world.current_tick);
    print_metrics(world);

    std::printf("\n--- Performance ---\n");
    std::printf("Wall time:    %.1f ms (%.1f ms/tick avg, %.1f ms max)\n", wall_ms,
                total_tick_ms / args.ticks, max_tick_ms);
    std::printf("NPCs:         %zu\n", world.significant_npcs.size());
    std::printf("Businesses:   %zu\n", world.npc_businesses.size());
    std::printf("Markets:      %zu\n", world.regional_markets.size());
    std::printf("Evidence:     %zu\n", world.evidence_pool.size());
    std::printf("Obligations:  %zu\n", world.obligation_network.size());

    // Province summary
    std::printf("\n--- Provinces ---\n");
    for (const auto& p : world.provinces) {
        std::printf("  [%u] %-20s pop=%u infra=%.2f agri=%.2f deposits=%zu markets=%zu npcs=%zu\n",
                    p.id, p.fictional_name.c_str(), p.demographics.total_population,
                    static_cast<double>(p.infrastructure_rating),
                    static_cast<double>(p.agricultural_productivity), p.deposits.size(),
                    p.market_ids.size(), p.significant_npc_ids.size());
    }

    return 0;
}
