# Reusable world generator.
#
# A library of its own: it knows no game and has no economy. It must not
# include or link anything from simulation/ or ui/ (checked in CI). The
# dependency goes the other way, from a game's adapter to this library.

# Making a planet takes some 1e10 steps, and unoptimised code makes the tests run for over
# an hour. So debug builds of this folder are optimised too. They keep their assertions,
# symbols and checked iterators. MSVC refuses its run-time checks (/RTC) together with /O2.
if(MSVC)
    string(REGEX REPLACE "/(Od|Ob0|RTC[1csu]+)" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(APPEND CMAKE_CXX_FLAGS_DEBUG " /O2")
else()
    string(APPEND CMAKE_CXX_FLAGS_DEBUG " -O2")
endif()

# The tables in data/ are built into the library, so it needs no files at run time.
# viewer/build.sh does the same.
foreach(table deposit_types periods magic_fields magic_zones)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/${table}.csv)
    file(READ data/${table}.csv WORLDGEN_TABLE)
    configure_file(data/embedded.inc.in generated/${table}.inc @ONLY)
endforeach()

add_library(worldgen STATIC
    src/atlas_io.cpp
    src/air.cpp
    src/climate.cpp
    src/csv.cpp
    src/delta_stage.cpp
    src/craters.cpp
    src/deltas.cpp
    src/deposit_types.cpp
    src/export.cpp
    src/generator.cpp
    src/geology.cpp
    src/grid.cpp
    src/habitation.cpp
    src/insolation.cpp
    src/magic.cpp
    src/magic_rules.cpp
    src/map_image.cpp
    src/meanders.cpp
    src/network.cpp
    src/origin.cpp
    src/periods.cpp
    src/places.cpp
    src/png.cpp
    src/plates.cpp
    src/rain.cpp
    src/random.cpp
    src/relief.cpp
    src/gorges.cpp
    src/hexagons.cpp
    src/ice.cpp
    src/rivers.cpp
    src/seasons.cpp
    src/spec_io.cpp
    src/streams.cpp
    src/terrain.cpp
    src/town_picture.cpp
    src/way_picture.cpp
    src/ways.cpp
)
target_include_directories(worldgen
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/generated
)
target_compile_features(worldgen PUBLIC cxx_std_20)
find_package(Threads REQUIRED)  # exports use all cores
target_link_libraries(worldgen PRIVATE h3 nlohmann_json::nlohmann_json Threads::Threads)
econlife_set_warnings(worldgen)
econlife_maybe_werror(worldgen)

add_executable(worldgen_cli cli/main.cpp)
set_target_properties(worldgen_cli PROPERTIES OUTPUT_NAME worldgen)
target_link_libraries(worldgen_cli PRIVATE worldgen)
econlife_set_warnings(worldgen_cli)
econlife_maybe_werror(worldgen_cli)

if(ECONLIFE_BUILD_TESTS)
    # Links the generator alone, which is itself the proof that it stands alone.
    add_executable(worldgen_tests
        tests/made_test.cpp
        tests/origin_test.cpp
        tests/atlas_test.cpp
        tests/air_test.cpp
        tests/climate_test.cpp
        tests/earth_test.cpp
        tests/export_test.cpp
        tests/geology_test.cpp
        tests/gorge_test.cpp
        tests/crater_test.cpp
        tests/delta_test.cpp
        tests/hexagon_test.cpp
        tests/ice_test.cpp
        tests/habitation_test.cpp
        tests/magic_test.cpp
        tests/meander_test.cpp
        tests/network_test.cpp
        tests/lake_test.cpp
        tests/parting_test.cpp
        tests/planet_test.cpp
        tests/spec_test.cpp
        tests/terrain_test.cpp
    )
    target_link_libraries(worldgen_tests PRIVATE Catch2::Catch2WithMain worldgen h3)
    # earth_test.cpp runs single stages.
    target_include_directories(worldgen_tests PRIVATE src)
    target_compile_definitions(worldgen_tests PRIVATE
        WORLDGEN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
        WORLDGEN_TEST_PLANETS="${CMAKE_CURRENT_BINARY_DIR}/test_planets/$<CONFIG>")
    # Tests share the planets they make. New code may make others, so they go at every link.
    add_custom_command(TARGET worldgen_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf
                "${CMAKE_CURRENT_BINARY_DIR}/test_planets/$<CONFIG>"
        VERBATIM)
    econlife_set_warnings(worldgen_tests)
    econlife_maybe_werror(worldgen_tests)
    econlife_relax_test_warnings(worldgen_tests)
    catch_discover_tests(worldgen_tests PROPERTIES LABELS "module")
endif()
