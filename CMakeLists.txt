cmake_minimum_required(VERSION 3.21)
project(WorldLoomEarthFields LANGUAGES CXX)
find_package(WorldLoom CONFIG REQUIRED)

set(EARTHFIELDS_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data" CACHE PATH
    "Local directory with the offline elevation, coastline, feature, climate and surface files")
if(NOT IS_DIRECTORY "${EARTHFIELDS_DATA_DIR}")
    message(FATAL_ERROR
        "earthfields needs a separate offline dataset. Set EARTHFIELDS_DATA_DIR to its directory. "
        "See the extension collection README for the file layout.")
endif()

worldloom_native_extension(
    MANIFEST extension.json
    RUNTIME globe.cpp planet.cpp paths.cpp archive.cpp terrain.cpp settlements.cpp surface.cpp
    RESOURCES "${EARTHFIELDS_DATA_DIR}")
