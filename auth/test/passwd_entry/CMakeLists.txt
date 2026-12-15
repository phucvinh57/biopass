add_executable(passwd_entry_test main.cpp)

target_link_libraries(passwd_entry_test PRIVATE biopass_core)

add_test(NAME passwd_entry COMMAND passwd_entry_test)
