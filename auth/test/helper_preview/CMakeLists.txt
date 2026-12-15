add_test(NAME helper_preview
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/run.sh $<TARGET_FILE:biopass-helper>
)
