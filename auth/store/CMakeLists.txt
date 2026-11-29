# Writes a user's root-owned Biopass data under /var/lib/biopass/users
# (docs/Data.md). Run as root through pkexec (com.ticklab.biopass.policy) or
# sudo. Shipped as /usr/libexec/biopass/biopass-store (tauri.conf.json).
add_library(biopass_legacy_import STATIC
    legacy_import.cc
)
set_target_properties(biopass_legacy_import PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(biopass_legacy_import PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
# biopass_image: every face image is decoded before it is stored.
target_link_libraries(biopass_legacy_import PUBLIC
    biopass_core
    biopass_image
    yaml-cpp::yaml-cpp
)

add_executable(biopass-store
    store_tool.cc
)

target_link_libraries(biopass-store
    biopass_legacy_import
)

install(TARGETS biopass-store RUNTIME DESTINATION "/usr/libexec/biopass")
