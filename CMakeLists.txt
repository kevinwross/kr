cmake_minimum_required(VERSION 3.28)

# The merged KR tree: one configure builds the host layer (krcm) and the compiler
# (krc). Components are directories the registry names; each one also builds
# standalone with its own project() so a component change can be checked without
# the whole tree.
project(kr VERSION 0.2.0 LANGUAGES CXX)

include(CTest)
include(cmake/KrLayout.cmake)

# ASan/UBSan is a whole-configure switch: the instrumented static libraries need
# the instrumented runtime at every link, including the links of targets whose
# component did not opt in itself. The flags are global here and duplicated by
# krc_apply_sanitizers(), which is harmless.
if(KRC_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "KRC_SANITIZE is supported on GCC/Clang only")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# The compiler's executed rows run the in-tree VM executables. The entries are
# generator expressions, resolved when the tests are generated; the krc suite
# treats a non-path entry as configured (KRC_VMS_ARE_TARGETS).
# (KRC_BUILD_TESTS is declared by the krc component, so this is not gated on it:
# an empty entry simply registers no executed row.)
set(KRC_VMS_ARE_TARGETS ON CACHE BOOL "" FORCE)
if(KR_WITH_KR32)
    set(KRC_KR32_VM "$<TARGET_FILE:kr32>" CACHE FILEPATH "" FORCE)
endif()
if(KR_WITH_KR216)
    set(KRC_KR216_VM "$<TARGET_FILE:kr216>" CACHE FILEPATH "" FORCE)
endif()
if(KR_WITH_KR232)
    set(KRC_KR232_VM "$<TARGET_FILE:kr232>" CACHE FILEPATH "" FORCE)
    set(KRC_KR232_BLANK_IMAGE
        "${CMAKE_BINARY_DIR}/vm/kr232/fixtures/blank-flip.kr232"
        CACHE FILEPATH "" FORCE)
endif()

foreach(component IN LISTS KR_COMPONENTS)
    add_subdirectory("${component}")
endforeach()

# Deleting a VM component must fail the configure rather than silently shrinking
# the compiler's executed suite into a green subset (migration §7.4).
if(KRC_BUILD_TESTS)
    foreach(_kr_vm IN ITEMS kr32 kr216 kr232)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vm/${_kr_vm}/CMakeLists.txt" AND
           NOT TARGET ${_kr_vm})
            message(FATAL_ERROR
                "the ${_kr_vm} component is in the tree but not built; the compiler's executed rows require all three VMs")
        endif()
    endforeach()
endif()

