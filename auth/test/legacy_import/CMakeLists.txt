add_executable(legacy_import_test main.cpp)

target_include_directories(legacy_import_test PRIVATE ${CMAKE_SOURCE_DIR}/test/common)
target_link_libraries(legacy_import_test PRIVATE biopass_legacy_import)

add_test(NAME legacy_import COMMAND legacy_import_test ${CMAKE_SOURCE_DIR}/test/config/defaults.yaml)
