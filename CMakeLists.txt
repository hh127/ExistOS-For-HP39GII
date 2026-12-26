cmake_minimum_required(VERSION 3.16)

include(ExternalProject)

set(CMAKE_TOOLCHAIN_FILE toolchain.cmake)
project(ExistOS-for-HP39gii VERSION 0.1.0)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_SHARED_LIBRARY_LINK_C_FLAGS "")
set(CMAKE_SHARED_LIBRARY_LINK_CXX_FLAGS "")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 11)


SET(BUILD_SHARED_LIBRARIES OFF)


include_directories(./)
include_directories(./include)

add_subdirectory(System)
add_subdirectory(OSLoader)

# OP-029 option B: release SHA-256 manifest for the unsigned development image.
# Not part of the default build: cmake --build build --target release-manifest
add_custom_target(release-manifest
    COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/Script/gen_release_manifest.cmake
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Generating release SHA-256 manifest (unsigned development image)"
    VERBATIM)


