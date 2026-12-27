# Sanitizer platform gap (DGX Medium, build/tests)

**Date:** 2026-12-27
**Owner:** `build-review-impl` (BUILD-02)
**Disposition:** DOC / NO-CODE — the Linux/Clang `linux-sanitize` row remains
the sanitizer gate; MSVC x64 ASan is not provisioned on the dev host. The lead
confirmed this DOC/NO-CODE disposition on 2026-12-27.

## Finding

`cmake/Sanitizers.cmake` (and the vendored `krc/cmake/Sanitizers.cmake`,
`krcm/cmake/Sanitizers.cmake`) reject `KRC_SANITIZE=ON` under MSVC. The primary
development host is MSVC, so ASan/UBSan never run in the everyday inner loop:
the only sanitizer evidence comes from `linux-sanitize` (Clang ASan+UBSan in
WSL/Linux).

## Evidence on this host (2026-12-27)

MSVC's AddressSanitizer needs the x64 runtime libraries from the Visual Studio
ASan component. The installed toolchain has only the i386 runtime:

```text
bin/Hostx64/x86/clang_rt.asan_dynamic-i386.dll
bin/Hostx86/x86/clang_rt.asan_dynamic-i386.dll
(no x86_64 clang_rt.asan* library or DLL)
```

Compiling and linking a one-line out-of-bounds probe with
`cl /nologo /fsanitize=address /EHsc /MDd /Zi` fails at link:

```text
LINK : fatal error LNK1104: cannot open file
       'clang_rt.asan_dynamic_runtime_thunk-x86_64.lib'
```

So simply enabling `/fsanitize=address` for MSVC x64 would make
`windows-msvc-*` builds fail at link on this host. MSVC also has no UBSan
equivalent, so the Clang Linux row is still needed for undefined-behaviour
coverage even if the ASan runtime is installed later.

## What was done

- Root `README.md` now states that `linux-sanitize` is the sanitizer row and
  that `KRC_SANITIZE=ON` is GCC/Clang-only (Linux).
- The configure-time error in `cmake/Sanitizers.cmake`, `krc/cmake/Sanitizers.cmake`
  and `krcm/cmake/Sanitizers.cmake` names the Linux presets and this note; it is
  a deliberate refusal, not a silent no-op.
- The vendored-module consistency row keeps the three copies identical.

## What the owner can do to close the gap

1. Install the Visual Studio **C++ AddressSanitizer** component on the Windows
   dev host (and any Windows CI host), verify the `x86_64` runtime DLL is on
   `PATH` for test processes, then add a dedicated MSVC ASan build/row —
   matching `/RTC` incompatibilities and DLL deployment must be handled; or
2. Keep the Linux/Clang sanitizer gate as the documented policy and record the
   Windows gap as accepted (current disposition).

`KRC_SANITIZE` must not be turned into an MSVC no-op: a green build without
instrumentation would be worse than the explicit refusal.
