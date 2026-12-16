# expect_exit.cmake — run a command and assert its EXACT exit status and a
# diagnostic, for CLI failure-path tests.
#
# CTest's PASS_REGULAR_EXPRESSION ignores the exit code entirely, and WILL_FAIL
# accepts any non-zero result, including a crash. This script requires both:
# the exact expected exit status (a crash reports a signal description or a
# different code, so it cannot match) AND the expected diagnostic text.
#
# Scratch: SCRATCH_PARENT is a directory dedicated to this harness. One lock
# file in it (file(LOCK), required) is held from before the scratch name is
# chosen until the process exits, so cooperating invocations are serialized
# through claim, execution and cleanup. The script claims run_<n> (first name
# that does not exist at all; files and symlinks are never adopted or touched)
# and removes ONLY that directory, on success and on failure. "@SCRATCH@" in
# ARGS, EXPECT_ABSENT and EXPECT_NO_CONTENT is replaced by the claimed directory;
# the command runs with it as its working directory. Needs CMake >= 3.14 for
# file(SIZE); the project requires 3.25.
#
# Usage (from add_test):
#   cmake -DCMD=<executable>
#         "-DARGS=a|b|@SCRATCH@/c"  arguments, '|'-separated (no ';' through ctest)
#         -DEXPECT_EXIT=<n>         exact required exit status
#         "-DEXPECT_REGEX=<regex>"  must match stdout+stderr
#         -DSCRATCH_PARENT=<dir>    harness-dedicated parent (created if missing)
#         [-DEXPECT_ABSENT=<path>]  must not exist after the run (proves nothing
#                                   was created); normally under @SCRATCH@
#         [-DEXPECT_NO_CONTENT=<path>]  may be absent or EMPTY (a destination
#                                   opened before the failure) but must hold no
#                                   bytes; stricter than "run succeeded"
#         -P expect_exit.cmake

foreach(_req CMD EXPECT_EXIT EXPECT_REGEX SCRATCH_PARENT)
    if(NOT DEFINED ${_req})
        message(FATAL_ERROR "expect_exit.cmake: ${_req} is required")
    endif()
endforeach()

# ── claim a scratch directory under one dedicated lock ──────────────────────
# SCRATCH_PARENT is a directory dedicated to this harness (created by the build
# system's controlled path, never a shared location). One lock file inside it is
# acquired (required: a timeout or error is fatal) BEFORE a name is chosen and
# is held until this process exits, i.e. through claim, execution and cleanup,
# so cooperating invocations are serialized and cannot race for a name.
# Deterministic names run_0, run_1, ...; an existing entry of any kind (file,
# directory, symlink — e.g. left by a crashed run or planted) is never adopted
# or touched: the script moves on to the next name.
if(IS_SYMLINK "${SCRATCH_PARENT}")
    message(FATAL_ERROR "expect_exit.cmake: ${SCRATCH_PARENT} is a symlink; refusing")
endif()
file(MAKE_DIRECTORY "${SCRATCH_PARENT}")
if(NOT IS_DIRECTORY "${SCRATCH_PARENT}" OR IS_SYMLINK "${SCRATCH_PARENT}")
    message(FATAL_ERROR "expect_exit.cmake: ${SCRATCH_PARENT} is not a plain directory")
endif()
set(_lockfile "${SCRATCH_PARENT}/harness.lock")
if(IS_SYMLINK "${_lockfile}")
    message(FATAL_ERROR "expect_exit.cmake: ${_lockfile} is a symlink; refusing")
endif()
file(LOCK "${_lockfile}" GUARD PROCESS TIMEOUT 300 RESULT_VARIABLE _lock_rc)
if(NOT _lock_rc EQUAL 0)
    message(FATAL_ERROR "expect_exit.cmake: could not acquire ${_lockfile}: ${_lock_rc}")
endif()

set(_scratch "")
foreach(_n RANGE 0 999)
    set(_cand "${SCRATCH_PARENT}/run_${_n}")
    if(EXISTS "${_cand}" OR IS_SYMLINK "${_cand}")
        continue()  # foreign or stale: never adopted, never removed
    endif()
    file(MAKE_DIRECTORY "${_cand}")
    if(IS_DIRECTORY "${_cand}" AND NOT IS_SYMLINK "${_cand}")
        set(_scratch "${_cand}")
        break()
    endif()
endforeach()
if(_scratch STREQUAL "")
    message(FATAL_ERROR "expect_exit.cmake: no free scratch name under ${SCRATCH_PARENT}")
endif()

set(_args "")
if(DEFINED ARGS AND NOT ARGS STREQUAL "")
    string(REPLACE "@SCRATCH@" "${_scratch}" _argstr "${ARGS}")
    string(REPLACE "|" ";" _args "${_argstr}")
endif()
set(_absent "")
if(DEFINED EXPECT_ABSENT AND NOT EXPECT_ABSENT STREQUAL "")
    string(REPLACE "@SCRATCH@" "${_scratch}" _absent "${EXPECT_ABSENT}")
endif()
set(_no_content "")
if(DEFINED EXPECT_NO_CONTENT AND NOT EXPECT_NO_CONTENT STREQUAL "")
    string(REPLACE "@SCRATCH@" "${_scratch}" _no_content "${EXPECT_NO_CONTENT}")
endif()

execute_process(
    COMMAND "${CMD}" ${_args}
    WORKING_DIRECTORY "${_scratch}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)

set(_all "${_out}${_err}")
message(STATUS "exit status: ${_rc}")
message(STATUS "output:\n${_all}")

set(_failure "")
if(NOT "${_rc}" STREQUAL "${EXPECT_EXIT}")
    set(_failure "expected exit status ${EXPECT_EXIT}, got '${_rc}'")
elseif(NOT _all MATCHES "${EXPECT_REGEX}")
    set(_failure "output does not match expected diagnostic: ${EXPECT_REGEX}")
elseif(NOT _absent STREQUAL "" AND EXISTS "${_absent}")
    set(_failure "${_absent} exists after a run that must not write it")
elseif(NOT _no_content STREQUAL "" AND EXISTS "${_no_content}")
    # An EMPTY file is allowed here (the tool opens its hash destination before
    # it knows the run will fail); any content could pass for a hash.
    file(SIZE "${_no_content}" _size)
    if(NOT _size EQUAL 0)
        set(_failure "${_no_content} has ${_size} bytes after a failed run; a hash must not be published")
    endif()
endif()

# Remove only the directory claimed above (the lock is still held), then report.
file(REMOVE_RECURSE "${_scratch}")
if(NOT _failure STREQUAL "")
    message(FATAL_ERROR "${_failure}")
endif()
