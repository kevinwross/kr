add_library(krdbg_kr32 STATIC kr32_adapter.cpp)
target_include_directories(krdbg_kr32
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(krdbg_kr32
    PUBLIC krdbg_core krdbg_kdbg
    PRIVATE krdbg_warnings kr32_warnings
            kr32::core kr32_container kr32_dis kr32_os_images kr32_host)
target_compile_features(krdbg_kr32 PUBLIC cxx_std_20)

# The dependency scanner's command line names this directory, and that text is
# embedded in the binary; the path-hygiene row forbids the source path there. No
# target in the tree uses C++20 modules, so scanning buys nothing.
set_target_properties(krdbg_kr32 PROPERTIES CXX_SCAN_FOR_MODULES OFF)
