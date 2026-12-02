# Doctor baseline — 2026-12-01

P0 artifact (`p0-checklist.md` §0.6). All values measured on the host that will run the
migration's Windows gates; re-check at each milestone rather than trusting this file.

## Host

| | |
|---|---|
| Machine | AMD Ryzen 9 9955HX, 16 cores / 32 logical processors |
| RAM | 61.7 GB |
| OS | Microsoft Windows 11 Pro 10.0.26300 (build 26300) |
| System disk | C: 1,573 GB free of 1,807 GB |
| Family root | `C:\Users\kevin\repos` |
| WSL | Ubuntu 26.04.1 LTS, kernel 6.18.58.1-microsoft-standard-WSL2 |
| WSL home | `/home/kevinro`, ext4 root on `/dev/sdd`, 943 GB free |

## Windows toolchain

| Tool | Version | Path |
|---|---|---|
| Visual Studio | 18.12.1 (Developer PowerShell banner) | `C:\Program Files\Microsoft Visual Studio\18\Community` |
| MSVC toolset | 14.52.37025 | `…\VC\Tools\MSVC\14.52.37025` |
| cl | 19.52.37029 for x64 | `…\VC\Tools\MSVC\14.52.37025\bin\Hostx64\x64\cl.exe` |
| cmake | 4.3.1-msvc1 | `…\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` |
| ctest | 4.3.1-msvc1 | same directory |
| ninja | 1.13.2 | `…\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe` |
| git | 2.56.1.windows.1 | `C:\Program Files\Git\cmd\git.exe` |
| node | v26.13.1 | `C:\Program Files\nodejs\node.exe` |
| Windows SDK | present | `C:\Program Files (x86)\Windows Kits\10\Include` |

None of cmake, ctest, ninja or cl is on the default `PATH`. Initialize with
`Launch-VsDevShell.ps1 -Arch x64 -HostArch x64 -SkipAutomaticLocation` (in-process) or
`cmd /c "call …\Common7\Tools\VsDevCmd.bat -arch=x64 -host_arch=x64 && …"`. Every agent
command must initialize its own environment; each tool call is a fresh process.

## WSL toolchain

| Tool | Version |
|---|---|
| cmake | 4.2.3 |
| ninja | 1.13.2 |
| SDL2 (pkg-config) | 2.32.10 |
| Mirrors | `/home/kevinro/mirrors/{krcompiler,kr32,kr216,kr232,krdbg,kr16}` |

Windows cmake is 4.3.1 and WSL cmake is 4.2.3; both satisfy the 3.28 minimum. The difference
is recorded, not harmonised.

## Doctor runs

`krcompiler/scripts/doctor.ps1 -Repo krcompiler` (with the dev environment): **exit 0**

```
cmake   4.3.1-msvc1   …\CMake\bin\cmake.exe
git     2.56.1        C:\Program Files\Git\cmd\git.exe
node    v26.13.1      C:\Program Files\nodejs\node.exe
cl      unknown version   …\Hostx64\x64\cl.exe
```

`cl` reports `unknown version` because `cl --version` is not a valid invocation; the banner
comes from running `cl` with no arguments. Pre-existing doctor quirk, not a missing tool.

`krcompiler/.agents/doctor.msvc.ps1`: **exit 0**

```
msvc    14.52.37025
cl      …\Hostx64\x64\cl.exe
studio  C:\Program Files\Microsoft Visual Studio\18\Community
sdk     C:\Program Files (x86)\Windows Kits\10\Include
cmake   4.3.1-msvc1 (path)
```

## Sandbox note (historical)

Under the earlier restricted agent sandbox, `vswhere`, `Launch-VsDevShell`,
`Enter-VsDevShell` and CMake configure all failed or hung: they need child-process pipes,
which that mode denied. The same commands succeed under full access, and a probe project
configured in 0.8 s, built and ran. The gate rules still say "run from an unrestricted
shell", because that is the property the gates actually require.
