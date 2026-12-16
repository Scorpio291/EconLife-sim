// golden_state_dump — cross-platform determinism gate.
//
// Builds a deterministic WorldState (fixed seed, NPC count, province count),
// runs the full base-game module pipeline for N ticks, serializes the final
// state through the existing PersistenceModule (which already enforces
// canonical ordering), then SHA-256s the resulting bytes and writes the
// hex digest to a file.
//
// The CI cross-platform-determinism job compares the hashes of every cell that
// publishes one. Windows publication is currently skipped, so today that is
// Linux Debug vs Release only; a divergence still means "same seed + same
// inputs" produced different bytes, which violates the determinism contract.
//
// Usage:
//   econlife_golden_dump --seed 42 --ticks 30 --npcs 200 --provinces 4
//                        --out hash.txt [--trace trace.txt]
//
// Notes:
//   * Uses test_world_factory rather than WorldGenerator so the harness has
//     no dependency on packages/base_game/ CSV files — those are loaded by
//     the CLI but would add cross-platform filesystem variability we don't
//     want to chase here.
//   * SHA-256, the per-tick trace and argument parsing live in golden_trace.*
//     so they are unit-tested (golden_trace_test.cpp). See golden_trace.h for
//     exactly what the trace's family fingerprints cover.
//   * Single-threaded ThreadPool for stricter determinism (matches the
//     "modules" determinism test). Province-parallel determinism is
//     covered separately in determinism_test.cpp.
//   * Exit status: 0 success, 1 I/O failure (hash OR trace), 2 bad arguments.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "../test_world_factory.h"
#include "golden_trace.h"
#include "modules/persistence/persistence_module.h"
#include "modules/register_base_game_modules.h"

using namespace econlife;
using namespace econlife::test;

namespace {

constexpr uint32_t kTraceDetailThroughTick = 3;

}  // namespace

int main(int argc, char** argv) {
    golden::Args args;
    std::string arg_error;
    switch (golden::parse_args(argc, argv, args, arg_error)) {
        case golden::ParseResult::help:
            golden::print_usage(stderr, argv[0]);
            return 0;
        case golden::ParseResult::error:
            std::fprintf(stderr, "[golden_dump] %s\n", arg_error.c_str());
            golden::print_usage(stderr, argv[0]);
            return 2;
        case golden::ParseResult::ok:
            break;
    }

    std::fprintf(stderr, "[golden_dump] seed=%llu ticks=%u npcs=%u provinces=%u out=%s\n",
                 static_cast<unsigned long long>(args.seed), args.ticks, args.npcs, args.provinces,
                 args.out_path.c_str());

    // Open (without truncating) and identity-check both destinations before any
    // work: aliases that only resolve once the files exist are rejected here,
    // while nothing has been truncated or written.
    golden::Outputs outs;
    std::string open_error;
    switch (golden::open_outputs(args, outs, open_error)) {
        case golden::OpenResult::ok:
            break;
        case golden::OpenResult::io_error:
            std::fprintf(stderr, "[golden_dump] %s\n", open_error.c_str());
            return 1;
        case golden::OpenResult::rejected:
            std::fprintf(stderr, "[golden_dump] %s\n", open_error.c_str());
            golden::print_usage(stderr, argv[0]);
            return 2;
    }

    auto wall_start = std::chrono::steady_clock::now();

    // Build world via the test factory — keeps the harness independent of
    // CSV-driven WorldGenerator so the only thing varying across platforms
    // is the simulation core itself.
    auto world = create_test_world(args.seed, args.npcs, args.provinces, /*goods_count=*/15);

    // Register the full base-game module pipeline. Single-threaded ThreadPool
    // is intentional: cross-platform divergence in the modules is what we're
    // hunting; thread-pool determinism is exercised elsewhere.
    PackageConfig config{};
    TickOrchestrator orchestrator;
    register_base_game_modules(orchestrator, config);
    orchestrator.set_config(config);
    orchestrator.finalize_registration();

    ThreadPool pool(1);

    // Binary mode: the trace is LF-only on every platform, so a Windows trace
    // and a Linux trace diff line-for-line.
    std::FILE* const trace = outs.trace;
    if (trace) {
        if (!golden::write_trace_tick(trace, world, kTraceDetailThroughTick)) {
            std::fprintf(stderr, "[golden_dump] trace write to %s failed at tick %u\n",
                         args.trace_path.c_str(), world.current_tick);
            golden::abandon_outputs(args, outs);
            return 1;
        }
    }
    // One tick per run_ticks call: run_ticks executes execute_tick once per
    // iteration either way, so this is the same execution as run_ticks(N).
    for (uint32_t i = 0; i < args.ticks; ++i) {
        run_ticks(world, orchestrator, pool, 1);
        if (trace && !golden::write_trace_tick(trace, world, kTraceDetailThroughTick)) {
            std::fprintf(stderr, "[golden_dump] trace write to %s failed at tick %u\n",
                         args.trace_path.c_str(), world.current_tick);
            golden::abandon_outputs(args, outs);
            return 1;
        }
    }
    if (trace) {
        const bool closed = golden::close_trace(trace);
        outs.trace = nullptr;  // closed either way; abandon_outputs must not re-close
        if (!closed) {
            std::fprintf(stderr, "[golden_dump] trace write to %s failed on close\n",
                         args.trace_path.c_str());
            golden::abandon_outputs(args, outs);
            return 1;
        }
    }

    // Serialize through the persistence layer — it walks every WorldState
    // field in canonical order and emits a flat byte stream (the LZ4 wrapper
    // is also deterministic given identical input bytes). Hashing this is
    // strictly stronger than hashing the test_world_factory's narrow
    // `serialize_world_state` helper.
    auto bytes = PersistenceModule::serialize(world);

    std::string hex = golden::sha256_hex(bytes);

    std::string write_error;
    if (!golden::write_hash_file(args, outs, hex, write_error)) {
        std::fprintf(stderr, "[golden_dump] %s\n", write_error.c_str());
        golden::abandon_outputs(args, outs);
        return 1;
    }

    auto wall_end = std::chrono::steady_clock::now();
    double wall_ms = std::chrono::duration<double, std::milli>(wall_end - wall_start).count();
    std::fprintf(stderr, "[golden_dump] tick=%u serialized=%zu bytes wall=%.1f ms sha256=%s\n",
                 world.current_tick, bytes.size(), wall_ms, hex.c_str());

    // Echo to stdout for human eyeballing (CI consumes the file, not stdout).
    std::printf("%s\n", hex.c_str());
    return 0;
}
