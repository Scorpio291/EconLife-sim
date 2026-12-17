# Determinism tests — verify identical output across runs and core counts

# Shared by econlife_golden_dump and its unit tests: SHA-256, the per-tick
# divergence trace and CLI parsing (golden_trace.h).
add_library(econlife_golden_trace STATIC
    golden_trace.cpp
)

target_link_libraries(econlife_golden_trace PUBLIC
    econlife_modules
)

target_include_directories(econlife_golden_trace PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

econlife_set_warnings(econlife_golden_trace)
econlife_maybe_werror(econlife_golden_trace)
econlife_relax_test_warnings(econlife_golden_trace)

add_executable(econlife_determinism_tests
    determinism_test.cpp
    golden_trace_test.cpp
)

target_link_libraries(econlife_determinism_tests PRIVATE
    Catch2::Catch2WithMain
    econlife_modules
    econlife_golden_trace
)

catch_discover_tests(econlife_determinism_tests
    PROPERTIES LABELS "determinism"
)

# Cross-platform determinism harness (issue #21).
# Standalone CLI: dumps a SHA-256 of the post-N-tick WorldState to a file.
# CI runs this on every (os, build_type) matrix cell and asserts the
# resulting hashes match across platforms — catches divergence that the
# per-platform determinism_test.cpp can't see.
add_executable(econlife_golden_dump
    golden_state_dump.cpp
)

target_link_libraries(econlife_golden_dump PRIVATE
    econlife_modules
    econlife_golden_trace
)

target_include_directories(econlife_golden_dump PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

econlife_set_warnings(econlife_golden_dump)
econlife_maybe_werror(econlife_golden_dump)
econlife_relax_test_warnings(econlife_golden_dump)

# CLI contract of the dump tool (PR #31 review F4/F5). expect_exit.cmake asserts
# the EXACT exit status AND the diagnostic AND that the hash file was not
# written; a crash or any other exit status fails (PASS_REGULAR_EXPRESSION alone
# would ignore the exit status, WILL_FAIL would accept a crash).
#   exit 2 = argument rejected before any work; exit 1 = I/O failure.
add_test(NAME golden_dump_rejects_same_out_and_trace
    COMMAND ${CMAKE_COMMAND}
        -DCMD=$<TARGET_FILE:econlife_golden_dump>
        "-DARGS=--ticks|1|--npcs|4|--provinces|1|--out|@SCRATCH@/same_path.txt|--trace|@SCRATCH@/same_path.txt"
        -DEXPECT_EXIT=2
        "-DEXPECT_REGEX=--out and --trace must name different files"
        -DSCRATCH_PARENT=${CMAKE_CURRENT_BINARY_DIR}/golden_harness_scratch
        "-DEXPECT_ABSENT=@SCRATCH@/same_path.txt"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_exit.cmake
)
set_tests_properties(golden_dump_rejects_same_out_and_trace PROPERTIES
    LABELS "determinism"
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "/dev/full")
    add_test(NAME golden_dump_fails_when_trace_cannot_be_written
        COMMAND ${CMAKE_COMMAND}
            -DCMD=$<TARGET_FILE:econlife_golden_dump>
            "-DARGS=--ticks|1|--npcs|4|--provinces|1|--out|@SCRATCH@/hash.txt|--trace|/dev/full"
            -DEXPECT_EXIT=1
            "-DEXPECT_REGEX=trace write to /dev/full failed"
            -DSCRATCH_PARENT=${CMAKE_CURRENT_BINARY_DIR}/golden_harness_scratch
            "-DEXPECT_NO_CONTENT=@SCRATCH@/hash.txt"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_exit.cmake
    )
    set_tests_properties(golden_dump_fails_when_trace_cannot_be_written PROPERTIES
        LABELS "determinism"
    )
endif()

# ── FP-contraction regression guard (PR #31 review F1) ───────────────────────
# The root CMakeLists.txt forbids FP contraction with -ffp-contract=off. This
# guard compiles real simulation arithmetic with an EXPLICIT -O3 -mfma, so it
# can fuse on any FMA-capable x86-64 host whatever the toolchain's default
# -march, and checks it against a separately rounded reference.
#
#   econlife_fp_contract_guard   inherits the root flag. Passes now; FAILS if
#                                the root flag is removed.
#   econlife_fp_contract_control same kernel with -ffp-contract=fast appended.
#                                Passes only if it OBSERVES the divergence, so
#                                the guard cannot go vacuous on a toolchain that
#                                stops fusing.
#
# Assumptions (CMake/GCC/Clang behaviour, not re-verified here):
#   * target_compile_options land after CMAKE_CXX_FLAGS_<CONFIG>, so -O3 also
#     applies in Debug, and the control's -ffp-contract=fast lands after the
#     directory's -ffp-contract=off (last one wins).
#   * The guard must NOT set -ffp-contract itself and must NOT link
#     econlife_modules (see fp_contract_kernel.cpp: inline ODR copy).
# Not built on MSVC (no -ffp-contract / -mfma; policy is /fp:precise) or on
# non-x86-64 hosts (aarch64 always has FMA; a guard there needs no -mfma and
# a different CPU check — deferred).
include(CheckCXXCompilerFlag)
set(ECONLIFE_FP_GUARD_SUPPORTED OFF)
if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    check_cxx_compiler_flag(-mfma ECONLIFE_CXX_HAS_MFMA)
    if(ECONLIFE_CXX_HAS_MFMA)
        set(ECONLIFE_FP_GUARD_SUPPORTED ON)
    endif()
endif()

if(ECONLIFE_FP_GUARD_SUPPORTED)
    set(_econlife_sim_root ${CMAKE_CURRENT_SOURCE_DIR}/../..)

    add_library(econlife_fp_contract_kernel OBJECT fp_contract_kernel.cpp)
    target_include_directories(econlife_fp_contract_kernel PRIVATE
        ${_econlife_sim_root} ${_econlife_sim_root}/core)
    target_compile_options(econlife_fp_contract_kernel PRIVATE -O3 -mfma)

    add_library(econlife_fp_contract_kernel_fused OBJECT fp_contract_kernel.cpp)
    target_include_directories(econlife_fp_contract_kernel_fused PRIVATE
        ${_econlife_sim_root} ${_econlife_sim_root}/core)
    target_compile_options(econlife_fp_contract_kernel_fused PRIVATE
        -O3 -mfma -ffp-contract=fast)

    add_executable(econlife_fp_contract_guard
        fp_contract_guard_main.cpp
        $<TARGET_OBJECTS:econlife_fp_contract_kernel>
    )
    add_executable(econlife_fp_contract_control
        fp_contract_guard_main.cpp
        $<TARGET_OBJECTS:econlife_fp_contract_kernel_fused>
    )
    target_compile_definitions(econlife_fp_contract_control PRIVATE
        ECONLIFE_FP_CONTRACT_CONTROL=1)

    foreach(_t econlife_fp_contract_kernel econlife_fp_contract_kernel_fused
               econlife_fp_contract_guard econlife_fp_contract_control)
        target_include_directories(${_t} PRIVATE ${_econlife_sim_root} ${_econlife_sim_root}/core)
        econlife_set_warnings(${_t})
        econlife_maybe_werror(${_t})
        econlife_relax_test_warnings(${_t})
    endforeach()

    add_test(NAME fp_contract_guard COMMAND econlife_fp_contract_guard)
    add_test(NAME fp_contract_control COMMAND econlife_fp_contract_control)
    set_tests_properties(fp_contract_guard fp_contract_control PROPERTIES
        LABELS "determinism"
        SKIP_RETURN_CODE 77
    )
else()
    message(STATUS "FP-contraction guard not built (needs non-MSVC x86-64 with -mfma)")
endif()
