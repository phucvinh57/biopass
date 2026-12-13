# Bundled libcamera. Its C++ ABI is unstable and its soname changes every
# minor release, so we build a pinned version and ship it (like ONNX Runtime).
# Pipelines: uvcvideo for USB/IR webcams; simple + SoftISP for MIPI cameras
# without a hardware ISP (e.g. Intel IPU6, #169).

include(ExternalProject)

set(LIBCAMERA_VERSION "v0.8.0")

# libcamera compiles in absolute IPA paths, so build for the final package
# layout (must match app/src-tauri/tauri.conf.json), staged via DESTDIR:
#   libcamera.so.X.Y   /usr/lib/biopass/                  (found via RUNPATH)
#   IPA modules        /usr/lib/biopass/libcamera/ipa/     (libdir/libcamera/ipa)
#   proxy workers      /usr/lib/biopass/libcamera/         (libexecdir/libcamera)
#   IPA tuning files   /usr/share/biopass/libcamera/ipa/   (datadir/libcamera/ipa)
#   configuration      /etc/biopass/libcamera/             (sysconfdir/libcamera)
# Private data/sysconf dirs keep a system libcamera's files out.
set(LIBCAMERA_PREFIX     "/usr")
set(LIBCAMERA_LIBDIR     "lib/biopass")
set(LIBCAMERA_DATADIR    "share/biopass")
set(LIBCAMERA_SYSCONFDIR "/etc/biopass")

set(LIBCAMERA_STAGING "${CMAKE_BINARY_DIR}/libcamera")
set(LIBCAMERA_ROOT    "${LIBCAMERA_STAGING}${LIBCAMERA_PREFIX}")
set(LIBCAMERA_SODIR   "${LIBCAMERA_ROOT}/${LIBCAMERA_LIBDIR}")
# Headers land in <prefix>/include/libcamera/libcamera/*.h.
set(LIBCAMERA_INCDIR  "${LIBCAMERA_ROOT}/include/libcamera")
file(MAKE_DIRECTORY "${LIBCAMERA_INCDIR}")
# RUNPATH of everything libcamera installs (meson keeps link-arg rpaths on
# install): $ORIGIN lets libcamera.so find libcamera-base.so next to it; the
# absolute dir lets softisp_ipa_proxy (in libcamera/) find both, also when exec'd
# AT_SECURE, where ld.so expands an executable's $ORIGIN only into trusted dirs.
set(LIBCAMERA_RPATH "$ORIGIN:${LIBCAMERA_PREFIX}/${LIBCAMERA_LIBDIR}")

# libcamera falls back to the libyaml wrap only when the system has no yaml-0.1.
# It is third-party, so hide its compiler warnings. Pass the option only then:
# meson rejects options for a subproject it doesn't configure.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SYSTEM_YAML QUIET yaml-0.1)
set(LIBCAMERA_LIBYAML_ARGS "")
if(NOT SYSTEM_YAML_FOUND)
    set(LIBCAMERA_LIBYAML_ARGS -Dlibyaml:warning_level=0)
endif()

ExternalProject_Add(libcamera_ext
    GIT_REPOSITORY https://gitlab.freedesktop.org/camera/libcamera.git
    GIT_TAG        ${LIBCAMERA_VERSION}
    GIT_SHALLOW    TRUE
    # Never link gnutls/libcrypto (#176); IPAs are then unsigned and run isolated.
    PATCH_COMMAND  ${CMAKE_COMMAND} -DLIBCAMERA_SOURCE_DIR=<SOURCE_DIR>
        -P ${CMAKE_CURRENT_LIST_DIR}/PatchLibcameraNoCrypto.cmake
    CONFIGURE_COMMAND meson setup --buildtype=release
        --prefix=${LIBCAMERA_PREFIX} --libdir=${LIBCAMERA_LIBDIR}
        --libexecdir=${LIBCAMERA_LIBDIR} --datadir=${LIBCAMERA_DATADIR}
        --sysconfdir=${LIBCAMERA_SYSCONFDIR}
        -Dcpp_link_args=-Wl,-rpath,${LIBCAMERA_RPATH}
        -Dpipelines=uvcvideo,simple -Dipas=softisp -Dgstreamer=disabled -Dv4l2=disabled
        -Dcam=disabled -Dqcam=disabled -Dlc-compliance=disabled
        -Dtracing=disabled -Ddocumentation=disabled -Dpycamera=disabled -Dtest=false -Dudev=enabled
        ${LIBCAMERA_LIBYAML_ARGS}
        <BINARY_DIR> <SOURCE_DIR>
    BUILD_COMMAND   ninja -C <BINARY_DIR>
    INSTALL_COMMAND ${CMAKE_COMMAND} -E env DESTDIR=${LIBCAMERA_STAGING} ninja -C <BINARY_DIR> install
    BUILD_BYPRODUCTS ${LIBCAMERA_SODIR}/libcamera.so ${LIBCAMERA_SODIR}/libcamera-base.so
)

# Consumers link this; DT_NEEDED records the pinned soname (libcamera.so.0.8).
add_library(libcamera_bundled INTERFACE)
add_dependencies(libcamera_bundled libcamera_ext)
target_include_directories(libcamera_bundled INTERFACE ${LIBCAMERA_INCDIR})
target_link_libraries(libcamera_bundled INTERFACE
    ${LIBCAMERA_SODIR}/libcamera.so ${LIBCAMERA_SODIR}/libcamera-base.so)

# v0.8.0 -> 0.8
string(REGEX REPLACE "^v?([0-9]+)\\.([0-9]+).*" "\\1.\\2" LIBCAMERA_SOVER "${LIBCAMERA_VERSION}")

# Files Tauri bundles (see tauri.conf.json):
#   libcamera.so.X.Y, libcamera-base.so.X.Y      -> /usr/lib/biopass/
#   libcamera/ipa/ipa_softisp.so                 -> /usr/lib/biopass/libcamera/ipa/
#   libcamera/softisp_ipa_proxy                  -> /usr/lib/biopass/libcamera/
#   ipa/softisp/uncalibrated.yaml                -> /usr/share/biopass/libcamera/ipa/softisp/
set(LIBCAMERA_BUNDLE_DIR "${CMAKE_BINARY_DIR}/libcamera-bundle")
set(LIBCAMERA_PRIVDIR    "${LIBCAMERA_SODIR}/libcamera")
set(LIBCAMERA_IPA_DATA   "${LIBCAMERA_ROOT}/${LIBCAMERA_DATADIR}/libcamera/ipa")
ExternalProject_Add_Step(libcamera_ext stage_bundle
    DEPENDEES install
    BYPRODUCTS
        ${LIBCAMERA_BUNDLE_DIR}/libcamera.so.${LIBCAMERA_SOVER}
        ${LIBCAMERA_BUNDLE_DIR}/libcamera-base.so.${LIBCAMERA_SOVER}
        ${LIBCAMERA_BUNDLE_DIR}/libcamera/ipa/ipa_softisp.so
        ${LIBCAMERA_BUNDLE_DIR}/libcamera/softisp_ipa_proxy
        ${LIBCAMERA_BUNDLE_DIR}/ipa/softisp/uncalibrated.yaml
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${LIBCAMERA_BUNDLE_DIR}/libcamera/ipa" "${LIBCAMERA_BUNDLE_DIR}/ipa/softisp"
    # `cmake -E copy` follows symlinks: real files named by soname.
    COMMAND ${CMAKE_COMMAND} -E copy "${LIBCAMERA_SODIR}/libcamera.so.${LIBCAMERA_SOVER}"
            "${LIBCAMERA_BUNDLE_DIR}/libcamera.so.${LIBCAMERA_SOVER}"
    COMMAND ${CMAKE_COMMAND} -E copy "${LIBCAMERA_SODIR}/libcamera-base.so.${LIBCAMERA_SOVER}"
            "${LIBCAMERA_BUNDLE_DIR}/libcamera-base.so.${LIBCAMERA_SOVER}"
    COMMAND ${CMAKE_COMMAND} -E copy "${LIBCAMERA_PRIVDIR}/ipa/ipa_softisp.so"
            "${LIBCAMERA_BUNDLE_DIR}/libcamera/ipa/ipa_softisp.so"
    COMMAND ${CMAKE_COMMAND} -E copy "${LIBCAMERA_PRIVDIR}/softisp_ipa_proxy"
            "${LIBCAMERA_BUNDLE_DIR}/libcamera/softisp_ipa_proxy"
    COMMAND ${CMAKE_COMMAND} -E copy "${LIBCAMERA_IPA_DATA}/softisp/uncalibrated.yaml"
            "${LIBCAMERA_BUNDLE_DIR}/ipa/softisp/uncalibrated.yaml"
)
