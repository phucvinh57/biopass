set(REMOTE_HOST_TEST remote_host_test)

add_executable(${REMOTE_HOST_TEST} main.cpp)

target_include_directories(${REMOTE_HOST_TEST} PRIVATE
    ${CMAKE_SOURCE_DIR}/pam
)

add_test(NAME remote_host COMMAND ${REMOTE_HOST_TEST})
