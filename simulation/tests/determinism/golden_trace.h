#pragma once

// golden_trace — per-tick divergence trace and CLI parsing for econlife_golden_dump.
//
// Split out of golden_state_dump.cpp so the trace's coverage, integer fidelity,
// error reporting and argument validation can be unit-tested
// (golden_trace_test.cpp) rather than only described.
//
// WHAT IS THE GATE AND WHAT IS A DIAGNOSTIC
//   The gate is the SHA-256 of PersistenceModule::serialize(world) — every
//   persisted byte. The trace's `state=` column is the same digest per tick
//   (shortened to 16 hex chars). The five family fingerprints are DIAGNOSTIC:
//   they say which family split first. Each family enumerates the fields that
//   persistence writes for that record (write_nation / write_province /
//   write_npc / write_market / write_business in persistence_module.cpp), in
//   writer order, with integers hashed as integers. Coverage per family:
//     nations    — every scalar of write_nation incl. political cycle,
//                  province ids, diplomatic relations and the LOD1 profile
//                  (strings: name, currency code, archetype).
//     provinces  — geography, climate, deposits, demographics, the province
//                  scalars, community, political, conditions, significant NPC
//                  ids, the full cohort_stats block incl. the cohort map
//                  (group key hashed as a field, as persistence writes it),
//                  karst/trauma/region/nation, links, market ids, fisheries.
//                  Excluded: fictional_name, real_world_reference and
//                  h3_index, which are fixed at world build.
//     npcs       — every field of write_npc, including the CONTENTS of the
//                  memory log, both knowledge maps and the relationship graph,
//                  for BOTH collections persistence writes: significant_npcs
//                  then named_background_npcs, each behind its own tag and
//                  count (detail lines: "npc" and "bg_npc").
//     markets    — all seven market floats plus the two ids.
//     businesses — every field of write_business.
//   WorldState sections outside these five records (player, evidence tokens,
//   obligations, facilities, technology state, deferred queue, ...) are covered
//   only by `state=`. If `state=` differs while all five families agree, the
//   split is in one of those sections. When persistence gains a field in one of
//   these five records, add it here too: the coverage tests check the fields
//   that motivated this split, not every future field.

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "core/world_state/world_state.h"

namespace econlife::golden {

// SHA-256 (FIPS 180-4) hex digest of `bytes`.
std::string sha256_hex(const std::vector<uint8_t>& bytes);

struct FamilyFingerprints {
    uint64_t nations = 0;
    uint64_t provinces = 0;
    uint64_t npcs = 0;
    uint64_t markets = 0;
    uint64_t businesses = 0;
};

FamilyFingerprints fingerprint_families(const WorldState& w);

// The text of one tick's trace record: the summary line, then (when
// w.current_tick <= detail_through_tick) one line per province field, market,
// NPC and business. LF line endings only, on every platform.
std::string render_trace_tick(const WorldState& w, uint32_t detail_through_tick);

// Writes render_trace_tick() to `f` and flushes. Returns false if the write, the
// flush or the stream's error flag reports a failure — a trace that cannot be
// completed must fail the run, not leave CI holding a truncated diagnostic.
bool write_trace_tick(std::FILE* f, const WorldState& w, uint32_t detail_through_tick);

// fclose() with its result checked. Returns false on failure. `f` is closed
// (or invalid) afterwards either way.
bool close_trace(std::FILE* f);

// ── CLI ─────────────────────────────────────────────────────────────────────

struct Args {
    uint64_t seed = 42;
    uint32_t ticks = 30;
    uint32_t npcs = 200;
    uint32_t provinces = 4;
    std::string out_path;
    std::string trace_path;  // optional: per-tick fingerprints for locating a divergence
};

enum class ParseResult { ok, help, error };

// Parses argv into `out`. On ParseResult::error, `error` holds the reason.
// Numbers must be whole unsigned decimal strings within range (seed: uint64;
// ticks, npcs: uint32; provinces: 1..uint32 max) — no sign, whitespace, suffix
// or overflow.
// Rejects --out and --trace naming the same file: lexically, after
// std::filesystem::weakly_canonical, or — when both paths already exist — per
// std::filesystem::equivalent (catches hard links). Any resolution error is a
// rejection (fail closed). Aliases that only resolve once a file exists are
// left to open_outputs().
ParseResult parse_args(int argc, char** argv, Args& out, std::string& error);

enum class OpenResult {
    ok,
    io_error,  // a destination could not be opened (exit 1)
    rejected,  // --out and --trace are one file, or that cannot be determined (exit 2)
};

struct Outputs {
    std::FILE* trace = nullptr;  // null when no --trace
    std::ofstream hash;
};

// Output-path contract (no locking or staging is attempted):
//   * Concurrent runs must use distinct --out/--trace paths; sharing a path
//     between runs is unsupported and may interleave or lose data.
//   * No path is ever unlinked by this utility, on success or failure.
//   * A failure can leave a newly created EMPTY file, or a partial trace, at
//     either path. An empty or missing hash file is never a valid hash.
//   * A pre-existing hash file is untouched until the final hash write starts;
//     after that point nothing is promised about its previous contents.
//   * The trace is truncated as soon as the run starts producing output.
//
// Opens the destinations BEFORE the simulation runs, WITHOUT truncating either
// (append mode; a missing file is created), and then — once both exist — asks
// the filesystem whether they are the same file. That catches aliases no path
// comparison can (case-insensitive spellings, a dangling symlink made live by
// the trace's creation — which may leave an empty target behind — or a hard
// link). Only after the check passes is the trace truncated (regular files
// only; /dev/full etc. are left alone). A rejection truncates nothing; any
// error from the identity check is a rejection (fail closed). The hash file is
// truncated later, by write_hash_file(). On anything but ok the streams are
// closed.
OpenResult open_outputs(const Args& args, Outputs& outs, std::string& error);

// Closes both streams; removes nothing. Call on every failure after
// open_outputs() succeeded. Safe to call twice.
void abandon_outputs(const Args& args, Outputs& outs);

// Truncates the hash file (regular files only), writes `hex` + LF, closes and
// checks the stream. false on any failure (`error` set); a failed write
// best-effort empties the file so no partial digest remains.
bool write_hash_file(const Args& args, Outputs& outs, const std::string& hex,
                     std::string& error);

void print_usage(std::FILE* f, const char* prog);

}  // namespace econlife::golden
