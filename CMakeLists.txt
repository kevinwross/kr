cmake_minimum_required(VERSION 3.28)

# The merged KR tree: one configure builds the host layer (krcm) and the compiler
# (krc). Components are directories the registry names; each one also builds
# standalone with its own project() so a component change can be checked without
# the whole tree.
project(kr VERSION 0.2.0 LANGUAGES CXX)

include(CTest)
include(cmake/KrLayout.cmake)

foreach(component IN LISTS KR_COMPONENTS)
    add_subdirectory("${component}")
endforeach()
