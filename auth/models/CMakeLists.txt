# Installs models into the shared, root-owned store /var/lib/biopass/models
# (docs/Data.md). Run as root through pkexec (com.ticklab.biopass.policy) or
# sudo. Shipped as /usr/libexec/biopass/biopass-models (tauri.conf.json).
add_executable(biopass-models
    model_tool.cc
)

target_link_libraries(biopass-models
    biopass_core
)

install(TARGETS biopass-models RUNTIME DESTINATION "/usr/libexec/biopass")
