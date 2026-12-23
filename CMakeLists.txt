cmake_minimum_required(VERSION 3.24)
project(DuetStage LANGUAGES CXX)

set(ANOMALY_SOURCE_DIR "" CACHE PATH "Anomaly checkout for SDK compatibility testing")
if(ANOMALY_SOURCE_DIR)
    add_library(Anomaly::sdk INTERFACE IMPORTED)
    target_include_directories(Anomaly::sdk INTERFACE "${ANOMALY_SOURCE_DIR}/include")
    include("${ANOMALY_SOURCE_DIR}/cmake/sdk/AnomalyPlugin.cmake")
else()
    find_package(AnomalySDK CONFIG REQUIRED)
endif()
include(FetchContent)
set(JSON_BuildTests OFF)
set(JSON_Install OFF)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(nlohmann_json)

anomaly_add_plugin(duet_stage
    SOURCES src/plugin.cpp CameraDirector/native.cpp
    MANIFEST manifest.json
    PACKAGE_NAME DuetStage)
target_compile_features(duet_stage PRIVATE cxx_std_20)
target_compile_options(duet_stage PRIVATE /utf-8)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" manifest)
string(JSON duet_id GET "${manifest}" id)
string(JSON duet_version GET "${manifest}" version)
target_compile_definitions(duet_stage PRIVATE
    DUET_STAGE_ID="${duet_id}" DUET_STAGE_VERSION="${duet_version}"
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(duet_stage PRIVATE
    nlohmann_json::nlohmann_json ole32 shell32 uuid user32 xaudio2)
set_target_properties(duet_stage PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
