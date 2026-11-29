set(BUILTIN_MODELS_TEST builtin_models_test)

add_executable(${BUILTIN_MODELS_TEST} main.cpp)

target_include_directories(${BUILTIN_MODELS_TEST} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

target_link_libraries(${BUILTIN_MODELS_TEST} PRIVATE
    biopass_core
)

# Written by the app's tests (app/src-tauri/src/models.rs).
target_compile_definitions(${BUILTIN_MODELS_TEST} PRIVATE
    BUILTIN_MODELS_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../config/builtin_models.yaml"
)

add_test(NAME builtin_models COMMAND ${BUILTIN_MODELS_TEST})
