add_executable(store_request_test main.cpp)

target_include_directories(store_request_test PRIVATE ${CMAKE_SOURCE_DIR}/test/common)
target_link_libraries(store_request_test PRIVATE biopass_core)

add_test(NAME store_request COMMAND store_request_test ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)
