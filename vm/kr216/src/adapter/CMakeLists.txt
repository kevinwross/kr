# The core is linked, not compiled, by the same rule as the kr232 adapter above.
add_library(krdbg_kr216 STATIC kr216_adapter.cpp)
target_include_directories(krdbg_kr216
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(krdbg_kr216
    PUBLIC krdbg_core krdbg_kdbg kr216::core
    PRIVATE krdbg_warnings kr216_warnings)
target_compile_features(krdbg_kr216 PUBLIC cxx_std_20)

# The dependency scanner's command line names this directory, and that text is
# embedded in the binary; the path-hygiene row forbids the source path there. No
# target in the tree uses C++20 modules, so scanning buys nothing.
set_target_properties(krdbg_kr216 PROPERTIES CXX_SCAN_FOR_MODULES OFF)
