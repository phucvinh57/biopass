add_executable(fprint_dbus_test main.cpp)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FPRINT_DBUS_GLIB REQUIRED glib-2.0 gio-2.0)

target_include_directories(fprint_dbus_test PRIVATE ${FPRINT_DBUS_GLIB_INCLUDE_DIRS})
target_link_libraries(fprint_dbus_test PRIVATE biopass_fingerprint ${FPRINT_DBUS_GLIB_LIBRARIES})

add_test(NAME fprint_dbus COMMAND fprint_dbus_test)
set_tests_properties(fprint_dbus PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
