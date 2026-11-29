add_executable(keyring_session_test main.cpp)

target_link_libraries(keyring_session_test PRIVATE
    biopass_keyring
)

add_test(NAME keyring_session COMMAND keyring_session_test)
