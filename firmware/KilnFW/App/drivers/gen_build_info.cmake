# Regenerates build_info.h with the current git commit/dirty state and the
# wall-clock build time. Invoked via a custom target with no tracked
# dependencies (see CMakeLists.txt), so CMake/Ninja always reruns it on
# every build invocation rather than only when something it depends on
# changed -- a plain add_custom_command keyed on file timestamps would go
# stale between builds that don't touch this component's sources.
#
# PROJECT_ROOT is expected to be passed in via -DPROJECT_ROOT=... (the git
# working tree root, several directories above this component) and OUT via
# -DOUT=... (the header path to write).

find_package(Git QUIET)

set(commit "unknown")
set(dirty "1")

if(GIT_EXECUTABLE)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${PROJECT_ROOT}
        OUTPUT_VARIABLE commit_out
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE commit_result
        ERROR_QUIET
    )
    if(commit_result EQUAL 0 AND commit_out)
        set(commit ${commit_out})
    endif()

    # Scoped to this project's own directory (CMAKE_CURRENT_SOURCE_DIR's
    # parent, i.e. the UnitTest project root), not the whole kilnCtl repo --
    # this project lives in a much larger monorepo with unrelated
    # subprojects (PCB files, other boards, etc.) that get their own
    # in-progress changes; those shouldn't mark *this* firmware's build as
    # dirty.
    execute_process(
        COMMAND ${GIT_EXECUTABLE} status --porcelain -- "${THIS_PROJECT_DIR}"
        WORKING_DIRECTORY ${PROJECT_ROOT}
        OUTPUT_VARIABLE status_out
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE status_result
        ERROR_QUIET
    )
    if(status_result EQUAL 0)
        if(status_out STREQUAL "")
            set(dirty "0")
        else()
            set(dirty "1")
        endif()
    endif()
endif()

# WP8 (GITHUB_RELEASE_UPDATE_PLAN.md): identity the board compares a fetched release against.
# FW_RELEASE_VERSION is the release tag, exported as KILNCTL_RELEASE_VERSION by
# tools/make_release.ps1 (empty for any other build, so a dev build never claims a version).
# FW_PARTITIONS_SHA256 is sha256 of partitions.csv with CRLF normalised, exactly as
# tools/release_manifest.py computes compat.partitions_sha256.
set(release_version "")
if(DEFINED ENV{KILNCTL_RELEASE_VERSION} AND NOT "$ENV{KILNCTL_RELEASE_VERSION}" STREQUAL "")
    set(release_version "$ENV{KILNCTL_RELEASE_VERSION}")
    # Must accept exactly what update_tag_valid() (update_url.c, via update_semver.c) accepts:
    # core numbers 0 or 1-9 digits without a leading zero, a prerelease of non-empty dot-separated
    # [0-9A-Za-z-] identifiers (so '-' is allowed inside: "v1.2.3-rc-1") whose all-digit identifiers
    # have no leading zero, no build metadata, 6..32 characters in all. CMake regexes have no {n,m},
    # hence the spelled-out digit limit. tools/check_release_version_regex.ps1 reads the two
    # _RV_* variables below and keeps them in agreement with the host-test tag table.
    set(_RV_TAG_REGEX "^v(0|[1-9][0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?)(-[0-9A-Za-z.-]+)?$")
    set(_RV_REJECT_REGEXES "\\.\\.;^v[0-9.]+-\\.;\\.$;^v[0-9.]+-$;(^v[0-9.]+-|\\.)0[0-9]+(\\.|$)")
    string(LENGTH "${release_version}" _rv_len)
    set(_rv_ok TRUE)
    if(NOT release_version MATCHES "${_RV_TAG_REGEX}" OR _rv_len GREATER 32)
        set(_rv_ok FALSE)
    endif()
    foreach(_rv_rx IN LISTS _RV_REJECT_REGEXES)
        if(release_version MATCHES "${_rv_rx}")
            set(_rv_ok FALSE)
        endif()
    endforeach()
    if(NOT _rv_ok)
        # A release build that asked for a version must get it or fail: silently baking an empty
        # running version would make the board unable to tell an upgrade from a downgrade.
        message(FATAL_ERROR "KILNCTL_RELEASE_VERSION='${release_version}' is not a valid release tag "
                            "(vMAJOR.MINOR.PREREL as update_tag_valid() accepts, at most 32 characters).")
    endif()
endif()
# The env var does not trigger a reconfigure: a reused build dir can still carry the version it was
# configured with (esp_app_desc_t.version), in either direction. Only checked when the caller passed
# CONFIGURED_RELEASE_VERSION (the normal build); unset env and empty configured value always agree.
if(DEFINED CONFIGURED_RELEASE_VERSION OR NOT "${release_version}" STREQUAL "")
    if(NOT "${release_version}" STREQUAL "${CONFIGURED_RELEASE_VERSION}")
        message(FATAL_ERROR "KILNCTL_RELEASE_VERSION='${release_version}' but this build dir was configured "
                            "with '${CONFIGURED_RELEASE_VERSION}'; re-run cmake/idf.py reconfigure.")
    endif()
endif()
set(partitions_sha "")
if(EXISTS "${THIS_PROJECT_DIR}/partitions.csv")
    file(READ "${THIS_PROJECT_DIR}/partitions.csv" _praw)
    string(REPLACE "\r\n" "\n" _praw "${_praw}")
    string(SHA256 partitions_sha "${_praw}")
endif()

# M2: the dev PROJECT_VER (esp_app_desc_t.version, the semver an upload declares) is composed at CONFIGURE time
# from `git describe`; a reused build dir whose configure predates HEAD (a stale CMakeCache, 2026-12-18) bakes a
# semver naming another commit while FW_GIT_COMMIT (this script, every build) names HEAD. Fail the build then.
# Only a dev build (no release tag) is checked; CONFIGURED_PROJECT_VER is passed by the component CMakeLists.
if(DEFINED CONFIGURED_PROJECT_VER AND NOT "${CONFIGURED_PROJECT_VER}" STREQUAL "" AND "${release_version}" STREQUAL ""
   AND GIT_EXECUTABLE AND NOT "${commit}" STREQUAL "unknown")
    set(_pv "${CONFIGURED_PROJECT_VER}")
    string(REGEX REPLACE "-dirty$" "" _pv "${_pv}")
    set(_pv_hash "")
    if(_pv MATCHES "-g([0-9a-f]+)$")
        set(_pv_hash "${CMAKE_MATCH_1}")
    elseif(_pv MATCHES "^[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]+$")
        set(_pv_hash "${_pv}")
    endif()
    if(NOT "${_pv_hash}" STREQUAL "")
        string(LENGTH "${_pv_hash}" _pvh_len)
        string(LENGTH "${commit}" _c_len)
        if(_pvh_len GREATER _c_len)
            string(SUBSTRING "${_pv_hash}" 0 ${_c_len} _pv_cmp)
            set(_c_cmp "${commit}")
        else()
            set(_pv_cmp "${_pv_hash}")
            string(SUBSTRING "${commit}" 0 ${_pvh_len} _c_cmp)
        endif()
        if(NOT "${_pv_cmp}" STREQUAL "${_c_cmp}")
            message(FATAL_ERROR "stale PROJECT_VER: configured '${CONFIGURED_PROJECT_VER}' names commit '${_pv_hash}' but HEAD is "
                                "'${commit}'. The configure step is older than HEAD (stale CMakeCache); re-run "
                                "build_kilnfw(target='reconfigure') (or cmake/idf.py reconfigure) so the image's semver names the commit it is built from.")
        endif()
    else()
        # Exactly on a tag: the configured version must be the tag HEAD carries.
        execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --exact-match HEAD
                        WORKING_DIRECTORY ${PROJECT_ROOT} OUTPUT_VARIABLE _exact
                        OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _exact_rc ERROR_QUIET)
        if(NOT _exact_rc EQUAL 0 OR NOT "${_exact}" STREQUAL "${_pv}")
            message(FATAL_ERROR "stale PROJECT_VER: configured '${CONFIGURED_PROJECT_VER}' names no commit hash and HEAD "
                                "'${commit}' is not exactly that tag; re-run build_kilnfw(target='reconfigure').")
        endif()
    endif()
endif()

string(TIMESTAMP build_date "%Y-%m-%d" UTC)
string(TIMESTAMP build_time "%H:%M:%SZ" UTC)

# Built up in one variable and written ONCE, not via a WRITE + several
# APPENDs against ${OUT} directly. Two overlapping build invocations (e.g.
# two concurrent build_kilnfw MCP calls, or a stray reconfigure racing a
# build) each running this target can interleave their WRITE/APPEND calls,
# which is exactly what produced a build_info.h containing a truncated
# `#define FW_GIT_DIRTY` with the tail of another line spliced in --
# "unknown type name 'by'" from the header comment. Writing to a temp file
# in the same directory and then file(RENAME)-ing it over ${OUT} makes the
# header atomic: MoveFileEx-on-Windows / rename(2)-on-POSIX replace the
# destination in one filesystem operation, so a concurrent reader/compiler
# always sees either the old complete header or the new complete header,
# never a partial one. The temp name includes the CMake process id so two
# overlapping runs don't also collide on the temp file itself.
set(_content "// Auto-generated on every build by gen_build_info.cmake -- do not edit, do not commit.\n")
string(APPEND _content "#ifndef BUILD_INFO_H\n#define BUILD_INFO_H\n\n")
string(APPEND _content "#define FW_GIT_COMMIT \"${commit}\"\n")
string(APPEND _content "#define FW_GIT_DIRTY ${dirty}\n")
string(APPEND _content "#define FW_RELEASE_VERSION \"${release_version}\"
")
string(APPEND _content "#define FW_PARTITIONS_SHA256 \"${partitions_sha}\"
")
string(APPEND _content "#define FW_BUILD_DATE \"${build_date}\"\n")
string(APPEND _content "#define FW_BUILD_TIME \"${build_time}\"\n")
string(APPEND _content "\n#endif // BUILD_INFO_H\n")

string(RANDOM LENGTH 8 _nonce)
set(_tmp "${OUT}.tmp.${_nonce}")
file(WRITE ${_tmp} "${_content}")
file(RENAME ${_tmp} ${OUT})
