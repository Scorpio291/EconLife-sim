// Planets that several tests look at, made once per build. Making one takes half a minute
// with the sanitizers on, and ctest runs every test in a process of its own.
#pragma once

#include <filesystem>
#include <string>

#include "worldgen/generator.h"

namespace made_detail {

inline std::filesystem::path place(const worldgen::WorldSpec& spec) {
    const std::string text = worldgen::spec_to_json(spec);
    uint64_t hash = 14695981039346656037u;
    for (const char c : text)
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211u;
    // The build empties this folder whenever it links the tests anew (see CMakeLists.txt).
    return std::filesystem::path(WORLDGEN_TEST_PLANETS) / std::to_string(hash);
}

}  // namespace made_detail

// The same planet as generate(spec): from the disk if a test has made it before. For tests
// of the planet itself; tests of settings or of repeatability should call generate.
inline worldgen::WorldAtlas made(const worldgen::WorldSpec& spec) {
    namespace fs = std::filesystem;
    const fs::path place = made_detail::place(spec);
    std::error_code ignored;
    if (fs::exists(place, ignored)) {
        try {
            return worldgen::load_atlas(place.string());
        } catch (const worldgen::WorldGenError&) {
            // Not whole: made again below.
        }
    }
    worldgen::WorldAtlas atlas = worldgen::generate(spec);
    // Written beside its place and then moved there, as another test may look for it now.
    // Only one test can create a folder, so the first free number is this test's own.
    fs::create_directories(place.parent_path());
    fs::path draft;
    int number = 0;
    do {
        draft = place;
        draft += "." + std::to_string(number++);
    } while (!fs::create_directory(draft));
    worldgen::save_atlas(atlas, draft.string());
    fs::rename(draft, place, ignored);
    if (ignored)
        fs::remove_all(draft, ignored);
    return atlas;
}
