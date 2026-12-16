// golden_trace_test — the golden dump's per-tick trace must locate what the
// state digest detects, keep integers exact, report write failures, and refuse
// to write the trace and the hash to one file (PR #31 review F2-F6).

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

#include "../test_world_factory.h"
#include "golden_trace.h"

using namespace econlife;
using namespace econlife::test;

namespace {

constexpr uint64_t kSeed = 4242;
constexpr uint32_t kAllDetail = 0xFFFFFFFFu;

// Two calls with one seed build identical worlds (WorldState is move-only).
WorldState small_world() {
    return create_test_world(kSeed, /*npc_count=*/4, /*province_count=*/2, /*goods_count=*/2);
}

// Mutate one float by the smallest representable step: a 1-ULP split is the
// size of the divergence the trace exists to locate.
void bump(float& v) { v = std::nextafter(v, std::numeric_limits<float>::infinity()); }

bool same_except_markets(const golden::FamilyFingerprints& a,
                         const golden::FamilyFingerprints& b) {
    return a.nations == b.nations && a.provinces == b.provinces && a.npcs == b.npcs &&
           a.businesses == b.businesses;
}

golden::ParseResult parse(std::vector<std::string> words, golden::Args& args,
                          std::string& error) {
    words.insert(words.begin(), "econlife_golden_dump");
    std::vector<char*> argv;
    for (auto& w : words)
        argv.push_back(w.data());
    argv.push_back(nullptr);
    return golden::parse_args(static_cast<int>(words.size()), argv.data(), args, error);
}

// A directory this test creates itself. Names come from a deterministic
// counter; ownership comes from the exclusive create: create_directory returns
// false when the name already exists (file, directory or symlink), so a
// pre-existing path is never adopted, and a collision just advances the counter
// (bounded retries). Permissions are whatever the platform default/umask gives;
// no owner-only guarantee is made or needed. The destructor removes ONLY the
// directory this object created (remove_all does not follow symlinks) and runs
// when a REQUIRE throws too.
class ScratchDir {
public:
    ScratchDir() {
        namespace fs = std::filesystem;
        static unsigned next = 0;
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        if (ec)
            return;
        for (int attempt = 0; attempt < 1000; ++attempt) {
            const fs::path cand = base / ("econlife_golden_" + std::to_string(next++));
            std::error_code cec;
            if (fs::create_directory(cand, cec) && !cec) {
                path_ = cand;
                return;
            }
        }
    }
    ~ScratchDir() {
        if (path_.empty())
            return;
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    bool ok() const { return !path_.empty(); }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::string slurp(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_file(const std::filesystem::path& p, const std::string& s) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << s;
}

}  // namespace

TEST_CASE("golden trace - identical worlds give identical fingerprints and text",
          "[determinism][golden_trace]") {
    auto a = small_world();
    auto b = small_world();
    const auto fa = golden::fingerprint_families(a);
    const auto fb = golden::fingerprint_families(b);
    REQUIRE(fa.nations == fb.nations);
    REQUIRE(fa.provinces == fb.provinces);
    REQUIRE(fa.npcs == fb.npcs);
    REQUIRE(fa.markets == fb.markets);
    REQUIRE(fa.businesses == fb.businesses);
    REQUIRE(golden::render_trace_tick(a, kAllDetail) == golden::render_trace_tick(b, kAllDetail));
}

TEST_CASE("golden trace - every serialized market float is fingerprinted and printed",
          "[determinism][golden_trace]") {
    // persistence write_market writes these seven floats. Before the fix only
    // spot/supply/demand were printed and equilibrium/adjustment were in
    // neither the fingerprint nor the detail.
    float RegionalMarket::* const fields[] = {
        &RegionalMarket::spot_price,           &RegionalMarket::equilibrium_price,
        &RegionalMarket::adjustment_rate,      &RegionalMarket::supply,
        &RegionalMarket::demand_buffer,        &RegionalMarket::import_price_ceiling,
        &RegionalMarket::export_price_floor,
    };
    for (size_t k = 0; k < std::size(fields); ++k) {
        CAPTURE(k);
        auto base = small_world();
        auto mut = small_world();
        REQUIRE_FALSE(mut.regional_markets.empty());
        bump(mut.regional_markets.front().*fields[k]);

        const auto fb = golden::fingerprint_families(base);
        const auto fm = golden::fingerprint_families(mut);
        CHECK(fb.markets != fm.markets);
        CHECK(same_except_markets(fb, fm));
        CHECK(golden::render_trace_tick(base, kAllDetail) !=
              golden::render_trace_tick(mut, kAllDetail));
    }
}

TEST_CASE("golden trace - province cohort scalars outside the old sample move the fingerprint",
          "[determinism][golden_trace]") {
    // Serialized by write_province but absent from the old province sample.
    float RegionCohortStats::* const fields[] = {
        &RegionCohortStats::working_age_fraction, &RegionCohortStats::dependency_ratio,
        &RegionCohortStats::specialist_fraction,  &RegionCohortStats::hardiness,
        &RegionCohortStats::codified_knowledge,   &RegionCohortStats::tech_food_mult,
        &RegionCohortStats::criminal_dominance_index,
    };
    for (size_t k = 0; k < std::size(fields); ++k) {
        CAPTURE(k);
        auto base = small_world();
        auto mut = small_world();
        REQUIRE(mut.provinces.front().cohort_stats != nullptr);
        bump((*mut.provinces.front().cohort_stats).*fields[k]);
        CHECK(golden::fingerprint_families(base).provinces !=
              golden::fingerprint_families(mut).provinces);
        CHECK(golden::render_trace_tick(base, kAllDetail) !=
              golden::render_trace_tick(mut, kAllDetail));
    }
}

TEST_CASE("golden trace - cohort population above 2^24 stays exact", "[determinism][golden_trace]") {
    // 16,777,216 and 16,777,217 are the same binary32 value; the old trace cast
    // population to float and could not tell them apart.
    auto lo = small_world();
    auto hi = small_world();
    REQUIRE(lo.provinces.front().cohort_stats != nullptr);
    lo.provinces.front().cohort_stats->total_population = 16777216u;
    hi.provinces.front().cohort_stats->total_population = 16777217u;

    CHECK(golden::fingerprint_families(lo).provinces != golden::fingerprint_families(hi).provinces);
    const std::string tlo = golden::render_trace_tick(lo, kAllDetail);
    const std::string thi = golden::render_trace_tick(hi, kAllDetail);
    CHECK(tlo != thi);
    CHECK(tlo.find("c.total_population 16777216\n") != std::string::npos);
    CHECK(thi.find("c.total_population 16777217\n") != std::string::npos);
}

TEST_CASE("golden trace - NPC collection contents are fingerprinted, not just sizes",
          "[determinism][golden_trace]") {
    SECTION("relationship trust at equal relationship count") {
        auto base = small_world();
        auto mut = small_world();
        REQUIRE_FALSE(base.significant_npcs.empty());
        Relationship r{};
        r.target_npc_id = 1;
        r.trust = 0.25f;
        base.significant_npcs.front().relationships.push_back(r);
        r.trust = 0.5f;
        mut.significant_npcs.front().relationships.push_back(r);
        REQUIRE(base.significant_npcs.front().relationships.size() ==
                mut.significant_npcs.front().relationships.size());
        CHECK(golden::fingerprint_families(base).npcs != golden::fingerprint_families(mut).npcs);
        CHECK(golden::render_trace_tick(base, kAllDetail) !=
              golden::render_trace_tick(mut, kAllDetail));
    }
    SECTION("memory entry weight at equal memory count") {
        auto base = small_world();
        auto mut = small_world();
        REQUIRE_FALSE(base.significant_npcs.empty());
        MemoryEntry m{};
        m.subject_id = 2;
        m.emotional_weight = 0.25f;
        base.significant_npcs.front().memory_log.push_back(m);
        m.emotional_weight = 0.5f;
        mut.significant_npcs.front().memory_log.push_back(m);
        CHECK(golden::fingerprint_families(base).npcs != golden::fingerprint_families(mut).npcs);
        CHECK(golden::render_trace_tick(base, kAllDetail) !=
              golden::render_trace_tick(mut, kAllDetail));
    }
}

TEST_CASE("golden trace - output is LF-only and starts with the summary line",
          "[determinism][golden_trace]") {
    auto w = small_world();
    const std::string t = golden::render_trace_tick(w, kAllDetail);
    CHECK(t.rfind("tick ", 0) == 0);
    CHECK(t.find('\r') == std::string::npos);
    CHECK_FALSE(t.empty());
    CHECK(t.back() == '\n');
}

TEST_CASE("golden trace - a stream that cannot be written reports failure",
          "[determinism][golden_trace]") {
    namespace fs = std::filesystem;
    auto w = small_world();

    SECTION("stream opened read-only") {
        ScratchDir scratch;
        REQUIRE(scratch.ok());
        const fs::path p = scratch.path() / "readonly.txt";
        write_file(p, "x");
        std::FILE* f = std::fopen(p.string().c_str(), "rb");
        REQUIRE(f != nullptr);
        CHECK_FALSE(golden::write_trace_tick(f, w, kAllDetail));
        std::fclose(f);
    }
    SECTION("null stream") { CHECK_FALSE(golden::write_trace_tick(nullptr, w, kAllDetail)); }
#ifdef __linux__
    SECTION("device with no space (/dev/full)") {
        std::FILE* f = std::fopen("/dev/full", "wb");
        if (f != nullptr) {
            CHECK_FALSE(golden::write_trace_tick(f, w, kAllDetail));
            golden::close_trace(f);
        }
    }
#endif
}

TEST_CASE("golden trace - --out and --trace must name different files",
          "[determinism][golden_trace]") {
    golden::Args args;
    std::string error;
    SECTION("identical spelling") {
        CHECK(parse({"--out", "result.txt", "--trace", "result.txt"}, args, error) ==
              golden::ParseResult::error);
        CHECK(error.find("different files") != std::string::npos);
    }
    SECTION("same file, different spelling") {
        CHECK(parse({"--out", "result.txt", "--trace", "./result.txt"}, args, error) ==
              golden::ParseResult::error);
    }
    SECTION("distinct files are accepted") {
        CHECK(parse({"--out", "hash.txt", "--trace", "trace.txt"}, args, error) ==
              golden::ParseResult::ok);
        CHECK(args.out_path == "hash.txt");
        CHECK(args.trace_path == "trace.txt");
    }
    SECTION("trace is optional") {
        CHECK(parse({"--out", "hash.txt"}, args, error) == golden::ParseResult::ok);
    }
    SECTION("--out is still required") {
        CHECK(parse({"--trace", "trace.txt"}, args, error) == golden::ParseResult::error);
    }
}

TEST_CASE("golden trace - hard-linked --out and --trace are the same file",
          "[determinism][golden_trace]") {
    // Two different paths, one inode: lexical and canonical comparison both say
    // "different", and the hash write would truncate the finished trace.
    namespace fs = std::filesystem;
    ScratchDir scratch;  // removed on scope exit, including after a failed REQUIRE
    REQUIRE(scratch.ok());
    const fs::path dir = scratch.path();
    std::error_code ec;
    const fs::path original = dir / "hash.txt";
    const fs::path alias = dir / "alias.txt";
    const fs::path other = dir / "other.txt";
    write_file(original, "x");
    write_file(other, "y");
    fs::create_hard_link(original, alias, ec);
    // Fail loudly rather than pass vacuously if the scratch filesystem cannot
    // make a hard link (ext4/tmpfs/NTFS all can).
    REQUIRE_FALSE(ec);
    REQUIRE(fs::hard_link_count(original) == 2);

    golden::Args args;
    std::string error;
    CHECK(parse({"--out", original.string(), "--trace", alias.string()}, args, error) ==
          golden::ParseResult::error);
    CHECK(error.find("different files") != std::string::npos);

    golden::Args args2;
    std::string error2;
    CHECK(parse({"--out", original.string(), "--trace", other.string()}, args2, error2) ==
          golden::ParseResult::ok);
}

TEST_CASE("golden dump lifecycle - open_outputs rejects aliases without destroying content",
          "[determinism][golden_trace]") {
    namespace fs = std::filesystem;
    ScratchDir scratch;
    REQUIRE(scratch.ok());
    const fs::path dir = scratch.path();
    std::error_code ec;

    golden::Args args;
    golden::Outputs outs;
    std::string error;

    SECTION("existing hard link: rejected, content untouched") {
        const fs::path original = dir / "hash.txt";
        const fs::path alias = dir / "trace.txt";
        write_file(original, "precious");
        fs::create_hard_link(original, alias, ec);
        REQUIRE_FALSE(ec);
        args.out_path = original.string();
        args.trace_path = alias.string();
        CHECK(golden::open_outputs(args, outs, error) == golden::OpenResult::rejected);
        CHECK(error.find("different files") != std::string::npos);
        CHECK(outs.trace == nullptr);
        CHECK(slurp(original) == "precious");  // nothing was truncated
        CHECK(fs::exists(original));            // pre-existing files are never removed
        CHECK(fs::exists(alias));
    }

#ifndef _WIN32
    SECTION("dangling symlink that the trace's creation makes live") {
        // --out names a link to a file that does not exist yet; --trace names
        // that file. No path comparison sees it; creating the trace resolves it.
        const fs::path target = dir / "shared.txt";
        const fs::path link = dir / "hash_link.txt";
        fs::create_symlink(target, link, ec);
        REQUIRE_FALSE(ec);
        REQUIRE_FALSE(fs::exists(target));
        args.out_path = link.string();
        args.trace_path = target.string();
        CHECK(golden::open_outputs(args, outs, error) == golden::OpenResult::rejected);
        CHECK(error.find("different files") != std::string::npos);
        CHECK(outs.trace == nullptr);
        // Nothing is unlinked: the link survives, and the target the trace's
        // creation made live is left behind EMPTY (documented), never with data.
        CHECK(fs::is_symlink(link));
        CHECK(fs::exists(target));
        CHECK(slurp(target).empty());
    }
#endif

    SECTION("distinct files: opened, trace truncated, hash left for write_hash_file") {
        const fs::path hash = dir / "hash.txt";
        const fs::path trace = dir / "trace.txt";
        write_file(hash, "old-hash");
        write_file(trace, "old-trace");
        args.out_path = hash.string();
        args.trace_path = trace.string();
        REQUIRE(golden::open_outputs(args, outs, error) == golden::OpenResult::ok);
        REQUIRE(outs.trace != nullptr);
        CHECK(slurp(trace).empty());
        CHECK(slurp(hash) == "old-hash");  // a failed run would leave it intact
        CHECK(golden::close_trace(outs.trace));
        outs.trace = nullptr;
        REQUIRE(golden::write_hash_file(args, outs, "abc", error));
        CHECK(slurp(hash) == "abc\n");
    }

    SECTION("abandon closes the streams and unlinks nothing") {
        const fs::path fresh_hash = dir / "fresh_hash.txt";
        const fs::path trace = dir / "trace.txt";
        args.out_path = fresh_hash.string();
        args.trace_path = trace.string();
        REQUIRE(golden::open_outputs(args, outs, error) == golden::OpenResult::ok);
        golden::abandon_outputs(args, outs);
        CHECK(outs.trace == nullptr);
        CHECK_FALSE(outs.hash.is_open());
        // A newly opened hash is allowed to be EMPTY, never absent-by-deletion
        // and never a digest.
        CHECK(fs::exists(fresh_hash));
        CHECK(slurp(fresh_hash).empty());
        CHECK(fs::exists(trace));
    }

    SECTION("failure before the hash write leaves a pre-existing hash byte-for-byte") {
        const fs::path hash = dir / "hash.txt";
        const fs::path trace = dir / "trace.txt";
        write_file(hash, "0123abcd\n");
        args.out_path = hash.string();
        args.trace_path = trace.string();
        REQUIRE(golden::open_outputs(args, outs, error) == golden::OpenResult::ok);
        golden::abandon_outputs(args, outs);  // e.g. a trace write failed
        CHECK(fs::exists(hash));
        CHECK(slurp(hash) == "0123abcd\n");
    }

    SECTION("a failed hash write leaves no digest") {
        const fs::path hash = dir / "hash.txt";
        args.out_path = hash.string();
        REQUIRE(golden::open_outputs(args, outs, error) == golden::OpenResult::ok);
        outs.hash.close();
        outs.hash.setstate(std::ios::badbit);  // stream no longer writable
        CHECK_FALSE(golden::write_hash_file(args, outs, "deadbeef", error));
        CHECK(fs::exists(hash));  // emptied, not removed
        CHECK(slurp(hash).empty());
    }
}

TEST_CASE("golden trace - integer arguments are whole, in range, and never reach the factory",
          "[determinism][golden_trace]") {
    golden::Args args;
    std::string error;
    const auto rejects = [&](std::vector<std::string> w) {
        golden::Args a;
        std::string e;
        w.insert(w.end(), {"--out", "h.txt"});
        const bool bad = parse(w, a, e) == golden::ParseResult::error;
        CAPTURE(e);
        return bad && e.find("invalid value for") != std::string::npos;
    };
    CHECK(rejects({"--provinces", "0"}));  // i % 0 in the world factory
    CHECK(rejects({"--provinces", "-1"}));
    CHECK(rejects({"--ticks", "12x"}));
    CHECK(rejects({"--ticks", " 5"}));
    CHECK(rejects({"--ticks", ""}));
    CHECK(rejects({"--ticks", "4294967296"}));  // uint32 max + 1
    CHECK(rejects({"--npcs", "99999999999999999999"}));
    CHECK(rejects({"--seed", "18446744073709551616"}));  // uint64 max + 1

    REQUIRE(parse({"--seed", "18446744073709551615", "--ticks", "4294967295", "--npcs", "0",
                   "--provinces", "1", "--out", "h.txt"},
                  args, error) == golden::ParseResult::ok);
    CHECK(args.seed == 18446744073709551615ULL);
    CHECK(args.ticks == 4294967295u);
    CHECK(args.npcs == 0u);
    CHECK(args.provinces == 1u);
}

TEST_CASE("golden trace - cohort group key is fingerprinted and printed",
          "[determinism][golden_trace]") {
    auto a = small_world();
    auto b = small_world();
    REQUIRE(a.provinces.front().cohort_stats != nullptr);
    PopulationCohort co{};
    co.size = 10;
    a.provinces.front().cohort_stats->cohorts.clear();
    b.provinces.front().cohort_stats->cohorts.clear();
    a.provinces.front().cohort_stats->cohorts[DemographicGroup::youth_urban] = co;
    b.provinces.front().cohort_stats->cohorts[DemographicGroup::youth_rural] = co;  // same values
    CHECK(golden::fingerprint_families(a).provinces != golden::fingerprint_families(b).provinces);
    const std::string ta = golden::render_trace_tick(a, kAllDetail);
    const std::string tb = golden::render_trace_tick(b, kAllDetail);
    CHECK(ta != tb);
    CHECK(ta.find("cohort.group") != std::string::npos);
}

TEST_CASE("golden trace - named background NPCs are fingerprinted and printed distinctly",
          "[determinism][golden_trace]") {
    auto base = small_world();
    auto moved = small_world();
    auto bumped = small_world();
    REQUIRE_FALSE(base.significant_npcs.empty());
    base.named_background_npcs.push_back(base.significant_npcs.front());
    moved.named_background_npcs.push_back(moved.significant_npcs.front());
    bumped.named_background_npcs.push_back(bumped.significant_npcs.front());
    bump(bumped.named_background_npcs.back().capital);

    const auto fb = golden::fingerprint_families(base);
    CHECK(fb.npcs != golden::fingerprint_families(small_world()).npcs);  // collection counted
    CHECK(fb.npcs != golden::fingerprint_families(bumped).npcs);         // contents hashed

    // The same single NPC in the other collection must not hash the same.
    const NPC one = small_world().significant_npcs.front();
    base.significant_npcs = {one};
    base.named_background_npcs.clear();
    moved.significant_npcs.clear();
    moved.named_background_npcs = {one};
    CHECK(golden::fingerprint_families(base).npcs != golden::fingerprint_families(moved).npcs);

    const std::string t = golden::render_trace_tick(bumped, kAllDetail);
    CHECK(t.find(" bg_npc ") != std::string::npos);
    CHECK(t.find(" npc ") != std::string::npos);
}
