# Third-party notices

The root notice is an index. Each component owns the full notice for what it ships,
because the notice has to travel with the installed package:

- `krc/THIRD_PARTY_NOTICES.md` — doctest (MIT, test-only, not installed).
- `krcm/THIRD_PARTY_NOTICES.md` — the presenter's JetBrains Mono subset (SIL OFL
  1.1), whose licence text and provenance install with the package.

SDL2 is a system dependency of the presenter's Linux backend and of the debugger; it
is linked, never vendored, and carries its own zlib licence in the system package.
