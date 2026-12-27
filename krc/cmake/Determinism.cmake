function(krc_add_cli_determinism_test target)
    add_test(
        NAME ${target}_cli_determinism
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:${target}>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_add.c
            -DDIAG_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sema_error.c
            -DKRC_TARGET=kr32
            -DWORK=${KRC_TEST_OUTPUT_DIR}/${target}_cli_determinism
            -P "${PROJECT_SOURCE_DIR}/cmake/CheckCliDeterminism.cmake"
    )
endfunction()
