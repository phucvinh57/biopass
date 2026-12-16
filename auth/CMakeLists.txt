cmake_minimum_required(VERSION 3.22)
# Read the version (env in CI, -DPROJECT_VERSION from Makefile) before
# project() clears it.
if(DEFINED ENV{PROJECT_VERSION})
    set(BIOPASS_VERSION $ENV{PROJECT_VERSION})
elseif(PROJECT_VERSION)
    set(BIOPASS_VERSION ${PROJECT_VERSION})
else()
    set(BIOPASS_VERSION 0.1.0)
endif()

project(biopass)
set(PROJECT_VERSION ${BIOPASS_VERSION})
message(STATUS "Project version: ${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD          20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
set(CMAKE_SKIP_BUILD_RPATH FALSE)
# Tauri ships the build-tree binaries as they are, so their build RUNPATH
# ships too, and biopass-helper runs as root. Keep it relative ($ORIGIN) and
# without the ':' padding CMake adds for install-time rewriting, since an empty
# RUNPATH entry is the current directory. Install then relinks.
set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
set(CMAKE_NO_BUILTIN_CHRPATH ON)

# The packages must start on Debian 13 (glibc 2.41) and Ubuntu 24.04 (2.39),
# but they are built on the Ubuntu 26.04 runner (glibc 2.43). glibc 2.43 moved
# the SVID errno handling of sqrtf and the other float math functions to new
# symbols, so a plain call built there needs GLIBC_2.43 and the package stops
# starting on older systems. -fno-math-errno lets GCC inline sqrtss instead of
# calling sqrtf, which keeps glibc 2.39 as the floor. Results are the same; only
# errno after a negative sqrt differs. .github/scripts/check_glibc.py guards it.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-fno-math-errno)
endif()

include(Dependencies.cmake)

set(FaceDetection_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/face/detection)
set(FaceRecognition_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/face/recognition)
set(FaceAntiSpoof_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/face/antispoofing)

add_subdirectory(core)
add_subdirectory(face)
add_subdirectory(fingerprint)
add_subdirectory(keyring)
add_subdirectory(models)
add_subdirectory(store)
add_subdirectory(pam)

# Shipped next to the bundled onnxruntime and libcamera in /usr/lib/biopass
# (tauri.conf.json): find them there, not through a global ld.so.conf.d entry.
set_target_properties(biopass_det biopass_reg biopass_as PROPERTIES
    BUILD_RPATH "$ORIGIN"
)

option(BUILD_TESTS "Build test configurations" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(test/camera)
    add_subdirectory(test/face_engine)
    add_subdirectory(test/antispoof)
    add_subdirectory(test/antispoof_output)
    add_subdirectory(test/pixel_convert)
    add_subdirectory(test/image_bounds)
    add_subdirectory(test/image_ops)
    add_subdirectory(test/detection_nms)
    add_subdirectory(test/camera_lifecycle)
    add_subdirectory(test/frame_sampling)
    add_subdirectory(test/frame_darkness)
    add_subdirectory(test/fs_user)
    add_subdirectory(test/helper_config)
    add_subdirectory(test/helper_preview)
    add_subdirectory(test/user_file)
    add_subdirectory(test/onnx_external_data)
    add_subdirectory(test/fprint_signal)
    add_subdirectory(test/fprint_dbus)
    add_subdirectory(test/auth_manager)
    add_subdirectory(test/helper_exit)
    add_subdirectory(test/remote_host)
    add_subdirectory(test/helper_argv)
    add_subdirectory(test/helper_wait)
    add_subdirectory(test/config_limits)
    add_subdirectory(test/config_validation)
    add_subdirectory(test/config_golden)
    add_subdirectory(test/camera_profile)
    add_subdirectory(test/user_paths)
    add_subdirectory(test/ir_presence)
    add_subdirectory(test/face_image_name)
    add_subdirectory(test/first_line)
    add_subdirectory(test/capture_policy)
    add_subdirectory(test/v4l2_capture)
    add_subdirectory(test/face_match)
    add_subdirectory(test/session_engine)
    add_subdirectory(test/face_camera_reuse)
    add_subdirectory(test/pkexec_uid)
    add_subdirectory(test/passwd_entry)
    add_subdirectory(test/tool_argv)
    add_subdirectory(test/keyring_services)
    add_subdirectory(test/keyring_session)
    add_subdirectory(test/authtok_channel)
    add_subdirectory(test/keyring_file)
    add_subdirectory(test/keyring_shadow)
    add_subdirectory(test/keyring_store)
    add_subdirectory(test/keyring_tpm)
    add_subdirectory(test/runpath)
    add_subdirectory(test/onnx_scan)
    add_subdirectory(test/store_request)
    add_subdirectory(test/root_store)
    add_subdirectory(test/legacy_import)
    add_subdirectory(test/builtin_models)
endif()

install(
    TARGETS biopass_det biopass_reg biopass_as
    COMPONENT applications
    RUNTIME DESTINATION "/usr/bin"
    LIBRARY DESTINATION "/usr/lib/biopass"
)
install(
    TARGETS biopass_pam
    LIBRARY DESTINATION "/lib/security"
)

install(
    DIRECTORY ${ONNXRUNTIME_LIB_DIR}/
    DESTINATION "/usr/lib/biopass"
    FILES_MATCHING PATTERN "*.so*"
)
