# OP-028: post-build validation of the STMP SB image written by elftosb.
# Fails the build if the image is missing, truncated, has a bad signature/version,
# or its declared image_size (in 16-byte blocks) does not match the file size.
#   cmake -DSB_FILE=<path> -P Script/verify_sb.cmake

if(NOT DEFINED SB_FILE OR SB_FILE STREQUAL "")
    message(FATAL_ERROR "verify_sb: SB_FILE not set")
endif()
if(NOT EXISTS "${SB_FILE}")
    message(FATAL_ERROR "verify_sb: missing image: ${SB_FILE}")
endif()

file(SIZE "${SB_FILE}" SB_SIZE)
if(SB_SIZE LESS 96)
    message(FATAL_ERROR "verify_sb: image too small (${SB_SIZE} B): ${SB_FILE}")
endif()

# Layout per tools/sbtools/sb.h:42-63 (packed, little-endian).
file(READ "${SB_FILE}" SB_B0 HEX OFFSET 0 LIMIT 96)

function(_le_u16 out hex off)
    math(EXPR o "${off} * 2")
    string(SUBSTRING "${hex}" ${o} 4 u)
    string(SUBSTRING "${u}" 0 2 lo)
    string(SUBSTRING "${u}" 2 2 hi)
    math(EXPR v "0x${hi}${lo}")
    set(${out} ${v} PARENT_SCOPE)
endfunction()

function(_le_u32 out hex off)
    math(EXPR o "${off} * 2")
    string(SUBSTRING "${hex}" ${o} 8 u)
    string(SUBSTRING "${u}" 0 2 b0)
    string(SUBSTRING "${u}" 2 2 b1)
    string(SUBSTRING "${u}" 4 2 b2)
    string(SUBSTRING "${u}" 6 2 b3)
    math(EXPR v "0x${b3}${b2}${b1}${b0}")
    set(${out} ${v} PARENT_SCOPE)
endfunction()

string(SUBSTRING "${SB_B0}" 40 8 SB_SIG)
if(NOT SB_SIG STREQUAL "53544d50")
    message(FATAL_ERROR "verify_sb: bad signature '${SB_SIG}' (expect 53544d50 = STMP): ${SB_FILE}")
endif()

string(SUBSTRING "${SB_B0}" 48 2 SB_MAJOR_HEX)
string(SUBSTRING "${SB_B0}" 50 2 SB_MINOR_HEX)
math(EXPR SB_MAJOR "0x${SB_MAJOR_HEX}")
math(EXPR SB_MINOR "0x${SB_MINOR_HEX}")
if(NOT SB_MAJOR EQUAL 1)
    message(FATAL_ERROR "verify_sb: unsupported major version ${SB_MAJOR}: ${SB_FILE}")
endif()

_le_u32(SB_BLOCKS "${SB_B0}" 28)
math(EXPR SB_EXPECT "${SB_BLOCKS} * 16")
if(NOT SB_SIZE EQUAL SB_EXPECT)
    message(FATAL_ERROR "verify_sb: size ${SB_SIZE} B != image_size ${SB_BLOCKS} blocks (${SB_EXPECT} B): ${SB_FILE}")
endif()

_le_u32(SB_FIRST_TAG "${SB_B0}" 32)
_le_u16(SB_HDR_BLOCKS "${SB_B0}" 44)
_le_u16(SB_NRSEC "${SB_B0}" 46)
_le_u16(SB_SECHDR "${SB_B0}" 48)
if(SB_NRSEC LESS 1)
    message(FATAL_ERROR "verify_sb: image declares no sections: ${SB_FILE}")
endif()
if(SB_HDR_BLOCKS LESS 1)
    message(FATAL_ERROR "verify_sb: header_size ${SB_HDR_BLOCKS} blocks is invalid: ${SB_FILE}")
endif()
math(EXPR SB_DATA_START "(${SB_HDR_BLOCKS} + ${SB_NRSEC} * ${SB_SECHDR}) * 16")
if(SB_DATA_START GREATER SB_SIZE)
    message(FATAL_ERROR "verify_sb: header+sections (${SB_DATA_START} B) exceed image size (${SB_SIZE} B): ${SB_FILE}")
endif()

message(STATUS "verify_sb: OK ${SB_FILE} (${SB_SIZE} B, ${SB_BLOCKS} blocks, v${SB_MAJOR}.${SB_MINOR}, ${SB_NRSEC} sections, first tag block ${SB_FIRST_TAG})")
