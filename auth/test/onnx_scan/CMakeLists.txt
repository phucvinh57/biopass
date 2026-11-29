add_executable(onnx_scan_test main.cpp)

target_include_directories(onnx_scan_test PRIVATE ${CMAKE_SOURCE_DIR}/test/common)
target_link_libraries(onnx_scan_test PRIVATE biopass_core)

add_test(NAME onnx_scan COMMAND onnx_scan_test ${CMAKE_SOURCE_DIR}/face/models)
