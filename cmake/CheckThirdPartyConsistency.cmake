# G-202: the vendored third-party copies that survive exist because components must
# build standalone, but two copies must never drift. This row compares the copies
# byte for byte after line-ending normalisation; one canonical copy is named first,
# the remaining copies must equal it.
#
#   cmake -DSOURCE=<repo root> -P CheckThirdPartyConsistency.cmake

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "CheckThirdPartyConsistency: SOURCE is required")
endif()

function(normalized_sha256 out path)
    set(full "${SOURCE}/${path}")
    if(NOT EXISTS "${full}")
        message(FATAL_ERROR "the third-party copy is missing: ${path}")
    endif()
    file(READ "${full}" content)
    string(REPLACE "\r\n" "\n" content "${content}")
    string(REPLACE "\r" "\n" content "${content}")
    string(SHA256 digest "${content}")
    set(${out} "${digest}" PARENT_SCOPE)
endfunction()

function(require_same canonical)
    normalized_sha256(expected "${canonical}")
    set(copies ${ARGN})
    foreach(copy IN LISTS copies)
        normalized_sha256(actual "${copy}")
        if(NOT actual STREQUAL expected)
            message(FATAL_ERROR
                "${copy} differs from ${canonical}; the vendored copies must stay identical "
                "so two test frameworks or two font assets cannot drift apart")
        endif()
    endforeach()
endfunction()

require_same("krc/third_party/doctest/doctest.h"
             "vm/kr32/third_party/doctest.h")
require_same("krc/third_party/doctest/LICENSE.txt"
             "vm/kr32/third_party/doctest.LICENSE.txt")
require_same("krcm/src/presenter/fonts/JetBrainsMono-Regular-Subset.ttf"
             "debugger/third_party/fonts/JetBrainsMono-Regular-Subset.ttf")
require_same("krcm/src/presenter/fonts/OFL-JetBrainsMono.txt"
             "debugger/third_party/fonts/OFL-JetBrainsMono.txt"
             "vm/kr32/third_party/fonts/OFL-JetBrainsMono.txt")
require_same("debugger/third_party/fonts/OFL-Inter.txt"
             "vm/kr32/third_party/fonts/OFL-Inter.txt")

message(STATUS "CheckThirdPartyConsistency: PASS (surviving vendored copies are identical)")
