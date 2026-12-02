# The component registry (migration.md §3.2). The root configure adds exactly the
# directories named here, in this order, and nothing else; a new component becomes
# part of the tree by editing this file rather than the root CMakeLists.
#
# Every component also builds standalone: each directory has its own project() and
# its own build entry point, so a component change is checked without the whole
# tree. The root build is the integration configure, not the only configure.

set(KR_COMPONENTS krcm krc debugger/surface vm/kr216 vm/kr232 vm/kr32 debugger)

option(KR_WITH_KRCM "Build the krcm host layer (display, presenter, vmcli)" ON)
option(KR_WITH_KRC "Build the compiler (krc, krld)" ON)
option(KR_WITH_KR216 "Build the kr216 VM" ON)
option(KR_WITH_KR232 "Build the kr232 VM" ON)
option(KR_WITH_KR32 "Build the kr32 VM" ON)
option(KR_WITH_DEBUGGER "Build the debugger" ON)

if(NOT KR_WITH_KRCM)
    list(REMOVE_ITEM KR_COMPONENTS krcm)
endif()
if(NOT KR_WITH_KRC)
    list(REMOVE_ITEM KR_COMPONENTS krc)
endif()
if(NOT KR_WITH_KR216)
    list(REMOVE_ITEM KR_COMPONENTS vm/kr216)
endif()
if(NOT KR_WITH_KR232)
    list(REMOVE_ITEM KR_COMPONENTS vm/kr232)
endif()
if(NOT KR_WITH_KR32)
    list(REMOVE_ITEM KR_COMPONENTS vm/kr32)
endif()
if(NOT KR_WITH_DEBUGGER)
    list(REMOVE_ITEM KR_COMPONENTS debugger/surface)
    list(REMOVE_ITEM KR_COMPONENTS debugger)
endif()

# P2 adds `vm/kr216` and `vm/kr32`, and P3 adds `debugger` to KR_COMPONENTS
# with matching KR_WITH_* switches. Until then they are not configured at all, so a
# missing component directory is not an error.
set(KR_FUTURE_COMPONENTS "")

# Guest roots are compiled by krc, never by the host compiler. They are registered
# here so the host/guest guard (migration.md §7.5) can reject a host target that
# names one; P2 adds each VM's guest tree as it is imported.
set(KR_GUEST_ROOTS "vm/kr216/src216" "vm/kr232/targets" "vm/kr32/kr32os")
