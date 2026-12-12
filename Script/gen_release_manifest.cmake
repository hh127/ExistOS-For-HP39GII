# OP-029 option B: generate the release SHA-256 manifest.
#
# The published image is a development / unsigned image: the SB container is
# packed with elftosb -z (public all-zero key), so it provides neither
# authenticity nor confidentiality. This script records the SHA-256 of the
# release artifacts so a download can be checked against the published
# manifest. Threat model and evidence: audit/03-design-OP-029.md.
#
# Usage:
#   cmake -DBUILD_DIR=<build dir> -P Script/gen_release_manifest.cmake
#   cmake --build <build dir> --target release-manifest   (wired in CMakeLists)
#
# Deterministic for a fixed SOURCE_DATE_EPOCH build, except OSLoader.sb: it
# embeds a random DEK and zero padding, so its hash changes on every build and
# is recorded for information only.

if(NOT BUILD_DIR)
    set(BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/../build")
endif()

set(OUT_FILE "${BUILD_DIR}/release-manifest.sha256")
set(ARTIFACTS
    "System/ExistOS.sys"
    "OSLoader/rom.bin"
    "OSLoader/OSLoader.sb"
)

execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
    OUTPUT_VARIABLE GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE GIT_RESULT
)
if(NOT GIT_RESULT STREQUAL "0")
    set(GIT_COMMIT "unknown")
endif()

if(DEFINED ENV{SOURCE_DATE_EPOCH} AND NOT "$ENV{SOURCE_DATE_EPOCH}" STREQUAL "")
    set(BUILT_AT "SOURCE_DATE_EPOCH=$ENV{SOURCE_DATE_EPOCH}")
else()
    set(BUILT_AT "SOURCE_DATE_EPOCH unset")
endif()

set(HASH_LINES)
set(SIZE_LINES)
foreach(ARTIFACT IN LISTS ARTIFACTS)
    set(FULL_PATH "${BUILD_DIR}/${ARTIFACT}")
    if(NOT EXISTS "${FULL_PATH}")
        message(FATAL_ERROR "release manifest: missing artifact ${FULL_PATH}")
    endif()
    file(SHA256 "${FULL_PATH}" HASH)
    file(SIZE "${FULL_PATH}" SIZE)
    list(APPEND HASH_LINES "${HASH}  ${ARTIFACT}")
    list(APPEND SIZE_LINES "# ${ARTIFACT}: ${SIZE} bytes")
endforeach()

set(HEADER_LINES
    "# ExistOS-For-HP39GII release manifest (OP-029 option B)"
    "# WARNING: development / UNSIGNED firmware image."
    "# The SB container is packed with elftosb -z (public all-zero key): no"
    "# authenticity, no confidentiality. Trust only files from the official"
    "# release page and verify them against the SHA-256 lines below."
    "# commit: ${GIT_COMMIT}"
    "# built-at: ${BUILT_AT}"
    "# note: OSLoader.sb embeds a random DEK and padding and is informational"
    "#       only. System/ExistOS.sys and OSLoader/rom.bin are reproducible"
    "#       when SOURCE_DATE_EPOCH is fixed."
    "#"
    "# verify with: cd <build dir> && sha256sum -c release-manifest.sha256"
    "#"
)

set(MANIFEST_LINES ${HEADER_LINES} ${HASH_LINES} "" "# sizes:" ${SIZE_LINES})
string(JOIN "\n" MANIFEST_TEXT ${MANIFEST_LINES})
file(WRITE "${OUT_FILE}" "${MANIFEST_TEXT}\n")
message(STATUS "release manifest written: ${OUT_FILE}")
foreach(LINE IN LISTS HASH_LINES)
    message(STATUS "  ${LINE}")
endforeach()
