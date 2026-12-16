cmake_minimum_required(VERSION 3.22)

add_library(biopass_core STATIC
    auth_manager.cc
    auth_config.cc
    camera_profile.cc
    fs_user.cc
    secure_dir.cc
    sha256.cc
    onnx_scan.cc
    passwd_entry.cc
    model_store.cc
    user_models.cc
    user_store.cc
    store_request.cc
    user_file.cc
    user_paths.cc
    user_data.cc
    user_log.cc
)

set_target_properties(biopass_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(biopass_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(biopass_core
    pthread
    yaml-cpp::yaml-cpp
    spdlog::spdlog_header_only
)
