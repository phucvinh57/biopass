add_executable(root_store_test main.cpp)

target_include_directories(root_store_test PRIVATE ${CMAKE_SOURCE_DIR}/test/common)
target_link_libraries(root_store_test PRIVATE biopass_core)

add_test(NAME root_store COMMAND root_store_test ${CMAKE_SOURCE_DIR}/test/config/defaults.yaml)
