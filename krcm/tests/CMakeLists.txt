set(KRC_TEST_OUTPUT_DIR "${PROJECT_BINARY_DIR}/stage/tests")
file(MAKE_DIRECTORY "${KRC_TEST_OUTPUT_DIR}")

add_executable(krcm_tests
    unit/main.cpp
    unit/test_display_service.cpp
    unit/test_display_surface.cpp
    unit/test_display_text.cpp
    unit/test_display_parity.cpp
    unit/test_vmcli.cpp
    unit/test_presenter.cpp
    unit/test_surface2.cpp
    unit/test_app.cpp
)
target_link_libraries(krcm_tests PRIVATE krcm::display krcm::vmcli krcm::presenter krcm::surface2 krcm::app)
target_include_directories(krcm_tests SYSTEM PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../krc/third_party/doctest")
if(WIN32)
    # The Win32 paint test includes the internal backend header for its GDI helper.
    target_include_directories(krcm_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/presenter")
endif()
target_compile_definitions(krcm_tests PRIVATE
    KRC_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
if(KRC_PRESENTER_BACKEND STREQUAL "sdl2")
    # The SDL2 teardown-scoping case links and calls SDL directly on Linux.
    target_compile_definitions(krcm_tests PRIVATE KRC_TEST_PRESENTER_SDL2=1)
endif()
target_compile_features(krcm_tests PRIVATE cxx_std_20)
krc_apply_warnings(krcm_tests)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.11 includes <ciso646>; libstdc++ 15 warns about it.
    target_compile_options(krcm_tests PRIVATE "-Wno-error=#warnings")
endif()
krc_apply_sanitizers(krcm_tests)

add_test(NAME krcm_tests COMMAND krcm_tests)
# The cross-VM display parity matrix (display_parity_matrix.h) runs on its own so a
# binding that drifts names itself instead of hiding in the whole-unit row. The other
# three rows are the same case table over each VM's guest front end.
add_test(NAME krcm_display_parity COMMAND krcm_tests "--test-case=display parity:*")
# The two contract surfaces also run on their own, so a failing row names itself.
add_test(NAME krcm_vmcli_unit COMMAND krcm_tests "--test-case=vmcli:*")
add_test(NAME krcm_presenter_unit COMMAND krcm_tests "--test-case=presenter:*")
add_test(NAME krcm_surface2_unit COMMAND krcm_tests "--test-case=surface2:*")
add_test(NAME krcm_app_unit COMMAND krcm_tests "--test-case=app:*")

# The presenter ships its font asset with its licence and provenance (ADR 0074);
# the assets row reads the source tree, the screenshot row writes its own work dir.
add_test(NAME krcm_presenter_assets
    COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckPresenterAssets.cmake)

add_executable(krcm_presenter_golden presenter/golden_main.cpp)
target_link_libraries(krcm_presenter_golden PRIVATE krcm::presenter)
target_compile_features(krcm_presenter_golden PRIVATE cxx_std_20)
krc_apply_warnings(krcm_presenter_golden)
krc_apply_sanitizers(krcm_presenter_golden)

add_test(NAME krcm_presenter_screenshot_golden
    COMMAND ${CMAKE_COMMAND}
            -DDRIVER=$<TARGET_FILE:krcm_presenter_golden>
            -DEXPECT=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/presenter/golden.ppm
            -DWORK=${KRC_TEST_OUTPUT_DIR}/krcm_presenter_screenshot
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckPresenterGolden.cmake)

# Installed-package evidence: each row installs this build into a private prefix
# and builds a separate project against find_package(krcm).
add_test(NAME krcm_display_package_consumer
    COMMAND ${CMAKE_COMMAND}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DWORK=${KRC_TEST_OUTPUT_DIR}/krcm_display_package
            "-DCONFIG=$<CONFIG>"
            -DSANITIZE=${KRC_SANITIZE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayPackage.cmake)
add_test(NAME krcm_presenter_package_consumer
    COMMAND ${CMAKE_COMMAND}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DWORK=${KRC_TEST_OUTPUT_DIR}/krcm_presenter_package
            "-DCONFIG=$<CONFIG>"
            -DEXPECT_BACKEND=${KRC_PRESENTER_BACKEND}
            -DSANITIZE=${KRC_SANITIZE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckPresenterPackage.cmake)
add_test(NAME krcm_vmcli_package_consumer
    COMMAND ${CMAKE_COMMAND}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DWORK=${KRC_TEST_OUTPUT_DIR}/krcm_vmcli_package
            "-DCONFIG=$<CONFIG>"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliPackage.cmake)
