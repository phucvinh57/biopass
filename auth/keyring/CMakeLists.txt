# Sealed login password for keyring unlock (docs/Keyring.md). Linked only by
# biopass-helper and biopass-keyring: libbiopass_pam.so (loaded into gdm, sudo,
# ...) and the Tauri app never pull in tpm2-tss or libcrypt.

add_library(biopass_keyring STATIC
    sealed_file.cc
    sealed_store.cc
    shadow_check.cc
    tpm_seal.cc
    tpm12_seal.cc
    tpm2_seal.cc
)

# TPM 1.2 fallback (tpm12_seal.cc) reaches the TPM through tcsd with trousers.
# Off by default so source builds don't need the libtspi headers. Release and CI
# builds turn it on. libtspi.so.1 is loaded with dlopen at run time, not
# linked, so the packages don't depend on trousers.
option(BIOPASS_TPM12 "Build the TPM 1.2 keyring fallback (needs trousers headers)" OFF)
if(BIOPASS_TPM12)
    find_path(TSPI_INCLUDE_DIR
        NAMES tspi.h
        PATH_SUFFIXES tss
        REQUIRED
    )
    target_compile_definitions(biopass_keyring PRIVATE BIOPASS_HAVE_TSPI=1)
    target_include_directories(biopass_keyring PRIVATE
        ${TSPI_INCLUDE_DIR}
    )
    target_link_libraries(biopass_keyring PRIVATE
        ${CMAKE_DL_LIBS}
    )
    message(STATUS "TPM 1.2 fallback: on (${TSPI_INCLUDE_DIR}/tspi.h, libtspi.so.1 loaded at run time)")
else()
    message(STATUS "TPM 1.2 fallback: off (-DBIOPASS_TPM12=ON to enable)")
endif()

set_target_properties(biopass_keyring PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(biopass_keyring PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(biopass_keyring PUBLIC
    biopass_core
    PkgConfig::TSS2
    PkgConfig::LIBCRYPT
)

# Run as root through pkexec (com.ticklab.biopass.policy). Shipped as
# /usr/libexec/biopass/biopass-keyring (tauri.conf.json).
add_executable(biopass-keyring
    keyring_tool.cc
)

target_link_libraries(biopass-keyring
    biopass_keyring
)

install(TARGETS biopass-keyring RUNTIME DESTINATION "/usr/libexec/biopass")

# Asks logind whether the user has a desktop session. Only biopass-helper links
# it; it already uses gio through biopass_fingerprint.
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)
add_library(biopass_session STATIC
    user_session.cc
)
set_target_properties(biopass_session PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(biopass_session PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(biopass_session PUBLIC
    PkgConfig::GIO
)
