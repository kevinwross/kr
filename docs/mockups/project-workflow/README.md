# krdbg project-workflow mockups

Approved 2026-12-19. These are the static 1440×937 mockups for
[`docs/project-workflow-implementation.md`](../../project-workflow-implementation.md).

| File | Screen |
|---|---|
| `00-mockup-board.png` | Contact sheet of all seven screens |
| `01-home.png` | Home — Continue, five recents, missing entry, Open/New/Examples |
| `02-editor-sources.png` | Editor / Sources — multi-select add/remove, reorder |
| `03-editor-runtime-libraries.png` | Editor / Runtime & Libraries — runtime, exclusive group, optional libraries, custom objects |
| `04-editor-boot-build.png` | Editor / Boot + Build — kernel choice, optimization, listings, Build & Debug |
| `05-editor-build-memory-map.png` | Editor / Build + Memory Map — Program/Kernel tabs, target regions, live spans |
| `06-project-picker-from-source.png` | Source-only debugger — PROJECT after BUILD opens the picker |
| `07-editor-return-to-debugger.png` | Editor — pinned RETURN TO DEBUGGER |

Notes: colours follow `debugger/src/ui/theme.h`; fonts are Segoe UI/Cascadia Mono
approximations of the app's embedded faces; sample data (formtest, recents, map
addresses) is illustrative. The "Minimal printf" row corresponds to the real
KR216 `printf` catalog group: `printf-standard` is the default full formatter
and `printf-minimal` the compact subset. The original working copies and
generator remain under the untracked `build/ui-mockups/` directory.
