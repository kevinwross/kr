# kr216's row of the `krvm surface 1` family table and its exit-status mapping
# (ADR 0074). The emulator parses against it and the CLI unit test reads the same
# copy, so a test cannot check a registration the executable does not use.
add_library(kr216_cli INTERFACE)
target_include_directories(kr216_cli INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(kr216_cli INTERFACE krcm::vmcli)

# The presenter is a front-end dependency: `kr216_present` wraps it for the emulator and for
# the host test that drives a headless session, while `kr216_core` stays free of a window
# backend. Without KR216_DISPLAY the library is not built and main.cpp compiles the
# display options out (see the KR216_HAS_PRESENTER definition below).
if(KR216_DISPLAY)
    add_library(kr216_present STATIC display_session.cpp)
    target_link_libraries(kr216_present PUBLIC krcm::presenter)
    target_link_libraries(kr216_present PRIVATE kr216_warnings)
    target_include_directories(kr216_present PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
endif()

add_executable(kr216_emu main.cpp)
target_link_libraries(kr216_emu PRIVATE kr216_core kr216_cli kr216_warnings)
if(KR216_DISPLAY)
    target_link_libraries(kr216_emu PRIVATE kr216_present)
    target_compile_definitions(kr216_emu PRIVATE KR216_HAS_PRESENTER=1)
endif()
set_target_properties(kr216_emu PROPERTIES OUTPUT_NAME kr216)
