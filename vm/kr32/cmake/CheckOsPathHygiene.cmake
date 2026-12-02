# Rejects a build host's path in a built OS image (gaps G-108, ADR 0020).
#
#   cmake -DROOT=<checkout> -DBINARIES="<a>;<b>" -P cmake/CheckOsPathHygiene.cmake
#
# The OS builders pass --source-root=<checkout>, so a recorded guest debug path is
# relative to the checkout root and the image is identical under any clone path.
# This row proves the claim by refusing the absolute checkout path in the images.

if(NOT DEFINED ROOT OR NOT DEFINED BINARIES)
    message(FATAL_ERROR "ROOT and BINARIES are required")
endif()

# Both spellings, because a recorded path can carry either separator and the host
# that built the image may not be the host that reads this error.
string(REPLACE "/" "\\" root_backslashes "${ROOT}")
set(patterns "${ROOT}" "${root_backslashes}")
# A path under the WSL mount or a Windows user profile is a host path even when it
# does not name this checkout.
list(APPEND patterns "/mnt/c/" "\\Users\\")

set(failures 0)
foreach(binary IN LISTS BINARIES)
    if(NOT EXISTS "${binary}")
        message(SEND_ERROR "OS image not found: ${binary}")
        math(EXPR failures "${failures} + 1")
        continue()
    endif()
    file(READ "${binary}" hex HEX)
    string(TOLOWER "${hex}" hex_lower)
    foreach(pattern IN LISTS patterns)
        string(HEX "${pattern}" needle)
        string(TOLOWER "${needle}" needle_lower)
        string(FIND "${hex_lower}" "${needle_lower}" position)
        if(position GREATER -1)
            math(EXPR byte "${position} / 2")
            message(SEND_ERROR
                "${binary} carries the build host's path at byte ${byte}: ${pattern}")
            math(EXPR failures "${failures} + 1")
        endif()
    endforeach()
endforeach()

if(failures GREATER 0)
    message(FATAL_ERROR "${failures} OS image path-hygiene failure(s)")
endif()
message(STATUS "OS images carry no build host path")
