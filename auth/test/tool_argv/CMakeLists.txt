add_test(NAME tool_argv
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/run.sh
        $<TARGET_FILE:biopass-store> $<TARGET_FILE:biopass-models> $<TARGET_FILE:biopass-keyring>
)
set_tests_properties(tool_argv PROPERTIES SKIP_RETURN_CODE 77)
