# The `krvm surface 1` CLI contract

Status: frozen for phase 1 (ADR 0074). The prose contract is this document; its
machine-readable form is the `--dump-schema` document, described by
[vm-cli.schema.json](vm-cli.schema.json) and published by the header-only
`krcm::vmcli` package.

The four VM executables (`kr32`, `kr16`, `kr216`, `kr232`) shared 49 option
spellings for about 26 concepts, four launch grammars, three meanings for
`--input`, two budget units and four budget-exhausted exit codes. Surface 1 gives
one grammar, one common core, a per-VM extension namespace, a deprecation window
and an opt-in family exit-code policy. It is a host-surface contract only: no
image, object, symbol, ABI or target descriptor changes, and the compiler's own
`krc` driver options are untouched.

## Invocation

```
<vm> vm <image> [options] [-- guest args]
```

- `<vm>` is the executable name: `kr32`, `kr16`, `kr216` or `kr232`.
- `vm` is the run subcommand. `kr216-emu` keeps its bare-name invocation for
  compatibility until it adopts the contract; surface 1 names the subcommand
  `vm` for all four.
- `<image>` is the first and only positional argument.
- Options are accepted in any order after the image. `--` stops option parsing;
  every following word is passed to the guest unchanged, including words that
  begin with `-`.
- `-h`, `--help`, `--version` and `--dump-schema` are handled anywhere before
  `--` and exit without running the image.
- A deprecated spelling is accepted and prints one warning; the canonical name
  appears in the same position with the same value.

The surface identifier is `krvm surface 1` (`krcm::vmcli::kSurface`). Every VM's
`--version` output begins with it, and its `--dump-schema` document says
`"surface": "krvm surface 1"`.

## The common core

One name per concept. A VM that supports a row accepts exactly that spelling;
the value's meaning never changes with the VM, but the default, the unit and the
address width stay per-VM where they cannot be unified. The matrix is the
contract a VM implements by the end of its adoption phase; the current binaries
accept the spellings recorded in the 49-spelling map below.

| Option | Value | Default | kr32 | kr16 | kr216 | kr232 | Meaning |
|---|---|---|---|---|---|---|---|
| `-h`, `--help` | flag | — | yes | yes | yes | yes | print the generated help and exit 0 |
| `--version` | flag | — | yes | yes | yes | yes | print the version tuple and exit 0 |
| `--dump-schema` | flag | — | yes | yes | yes | yes | print the family schema document and exit 0 |
| `--base <addr>` | address | kr32 `0x10000`, kr16 `0x0100`, kr232 `0` | yes | yes | no | yes | load a flat image at this address |
| `--max-steps <n>` | count | `0` (all four: no limit) | yes | yes | yes | yes | stop after n budget units; `0` means no limit |
| `--console` | flag | off | yes | yes | yes | yes | stdin/stdout are the guest console; stop at end of input |
| `--symbols <path>` | path | none | yes | yes | yes | yes | label trap reports from a `krc --dump-symbols` listing |
| `--trace` | flag | off | yes | yes | no | yes | print an instruction trace |
| `--stats` | flag | off | yes | yes | no | yes | print execution totals when the run stops |
| `--watch <addr>` | address | none | yes | yes | yes | yes | report every write to a word at this address |
| `--break <addr>` | address | none | yes | yes | yes | yes | dump state when the PC reaches this address |
| `--break-max <n>` | count | `1` | yes | yes | yes | yes | stop after n `--break` hits |
| `--watch-page <addr>` | address | none | yes | yes | yes | yes | report every write in the page containing this address |
| `--watch-fp` | flag | off | yes | yes | yes | yes | report every frame-pointer change |
| `--console-input <text>` | text | none | yes | no | yes | no | queue text on the console input device |
| `--console-inputfile <path>` | path | none | yes | no | yes | no | queue a file on the console input device |
| `--display-input <text>` | text | none | no | no | yes | yes | queue text on the display line-editor device |
| `--display-inputfile <path>` | path | none | no | no | yes | yes | queue a file on the display input device |
| `--keyboard-input <text>` | text | none | no | yes | no | no | queue text on the keyboard device |
| `--keyboard-inputfile <path>` | path | none | no | yes | no | no | queue a file on the keyboard device |
| `--display [auto\|window\|headless\|null]` | enum | `window` | no | no | yes | yes | present the guest display; `auto` is the compiled backend, `headless`/`null` is the null backend, `window` requires a platform window |
| `--display-source [auto\|framebuffer\|text]` | enum | kr232 `auto` | no | no | no | yes | what the display presents: the committed frame or the terminal grid |
| `--screenshot <path>` | path | none | no | no | yes | yes | write the last presented image as a binary PPM when the run stops |
| `--quiet` | flag | off | yes | yes | yes | yes | suppress deprecation warnings on stderr |
| `--exit-policy <legacy\|family>` | enum | `legacy` | yes | yes | yes | yes | choose the exit-status policy (see below) |

`--base` is deliberately not unified: it is part of each VM's loader contract.
kr32 loads at `0x10000` and translates a container's own base; kr16 loads a flat
binary at `0x0100`; kr232 treats `0` as "read the entry from `0x0100`"; a kr216
image carries its own addresses and has no `--base`.

`--max-steps` counts a different unit per VM and that unit is part of the
contract: kr16 counts **cycles**, the other three count **instructions**. The
default is `0` on all four — the family spelling for "no limit" — so a run with
no budget executes until the guest exits or stops for another reason. A VM
adopting surface 1 keeps its unit and documents it in its own help; it does not
silently reinterpret the number. A caller that needs an execution bound passes
one explicitly.

The five debug instruments (`--watch`, `--break`, `--break-max`, `--watch-page`,
`--watch-fp`) are common because their concept is common. Their output style is
not: each VM keeps the line format its own users and tests already read, and a
VM's help and reference document that format.

`--trace` and `--stats` are common names with per-VM content. kr32 prints
instruction words and tick totals; kr16 prints retired instructions and its
syscall trace under `--kr16.trace-syscalls`, and its cycles budget unit stays
beside `--max-steps`; kr232 declares both and its help documents what it counts.
kr216 declares neither: it dumps instructions with `--kr216.dump-disassembly`,
has no trace, and reports no execution totals.

## Input devices

Surface 1 splits the three meanings the old `--input` carried. Each device has a
text option and a file option, and a VM implements the devices it owns.

| Device | Text option | File option | Supported by | What the guest reads |
|---|---|---|---|---|
| console | `--console-input` | `--console-inputfile` | kr32, kr216 | the console / debug-serial byte stream |
| display | `--display-input` | `--display-inputfile` | kr216, kr232 | the display line editor (guest stdin) |
| keyboard | `--keyboard-input` | `--keyboard-inputfile` | kr16 | keyboard events |

The old `--input` meant console text on kr32 (`getchar`/serial console), display
text on kr232, console text on kr216 (debug serial) and a **keyboard file path**
on kr16. The old `--inputfile` followed the same per-VM device. The spelling map
records each resolution; a parser must not guess. `--console` is orthogonal: it
makes the console interactive and keeps a file script as its prefix, which is
what kr32's and kr16's current `--inputfile` did implicitly.

`--display-input` and `--display-inputfile` already existed on kr216 and become
the naming pattern for the other two devices: `<device>-input` for text and
`<device>-inputfile` for a file. Where a device existed only as a file source,
the text form is new and has no deprecated spelling to carry.

On all four VMs the old `--inputfile` also fell back to stdin once the script was
exhausted, which is the effect of `--console`. Under surface 1 that implication
belongs to the deprecated spelling only: an adopting parser keeps it for
`--inputfile`, while the canonical `<device>-inputfile` queues the script and
stops at its end unless `--console` is also given. The canonical form is the
explicit one; the alias keeps the current behavior.

## Display presentation

The display presentation group is `--display`, `--display-source`,
`--screenshot` and `--quiet` (ADR 0074). These are canonical surface-1 names with
no legacy spelling, so they have no row in the 49-spelling map below: a VM that
presents a display declares them in its own `VmSpec`. They have no aliases
either — kr232's local extensions used these same spellings, so a VM that
already parses one keeps accepting it without a deprecation warning.

| Option | Value | Default | Supported by | Meaning |
|---|---|---|---|---|
| `--display [auto\|window\|headless\|null]` | enum | `window` | kr232, kr216 | present the guest display; `auto` is the compiled backend (Win32 on Windows, SDL2 on Linux), `window` requires a platform window, `headless`/`null` select the null backend |
| `--display-source [auto\|framebuffer\|text]` | enum | `auto` | kr232 | present the committed framebuffer or the terminal grid; kr216 owns the terminal only and does not declare this name |
| `--screenshot <path>` | path | none | kr232, kr216 | write the last presented image as a binary P6 PPM when the run stops; with no `--display` it stays headless and writes the image without opening a window |
| `--quiet` | flag | off | kr32, kr16, kr216, kr232 | suppress the deprecation warnings on stderr |

Display is **on by default**: a run with no `--display` and no `--screenshot`
presents in a platform window — Win32 on Windows, SDL2 on Linux. `window` is the
default, `null` is the family spelling for the headless presenter backend, and
`headless` names the same mode, because the mode is what the guest run allows and
the backend is what the host runs. `auto` selects the compiled backend, as before.

An automated caller that must not open a window passes `--display=null`
explicitly; omitting the option is not headless. A VM that cannot open the
platform window reports a named host error and stops: status 125 under
`--exit-policy family`, and the VM's own host-error status under `legacy`.
`--screenshot` without `--display` is the no-option form that stays headless: it
writes the last image without opening a window.

The display group controls **presentation** only. It is orthogonal to the input
device options above: `--display-input` and `--display-inputfile` queue bytes for
the guest's line editor to read, and presentation changes nothing about what the
guest reads. The textual dump flags (`--kr216.display-dump`, `--kr232.transcript`)
stay separate from both; `--screenshot` writes the presented image, not a grid
dump. `--screenshot` alone leaves presentation headless; combined with
`--display=window` it writes the last image of that window's presenter, and with
`--display=null` it writes the null backend's image.

A valued display option accepts its value as the next argument or attached with
`=`: `--display window` and `--display=window` are the same option and value, as
are `--screenshot path` and `--screenshot=path`. The family parser applies the
same attached-value rule to every valued option; it is additive to surface 1 and
changes no existing command line.

Per-VM scope:

- **kr232** presents its committed framebuffer or its terminal grid, so it
  declares all four names (`--display-source` chooses between the two devices).
- **kr216** presents its text display, so it declares `--display`,
  `--screenshot` and `--quiet`; it has one display device and no
  `--display-source`.
- **kr32** has its own `gui` and `display` commands with their own
  `--headless`/`--screenshot` flags; it does not declare the display group, and
  its surface-1 adoption is a later phase (P3 below).
- **kr16** has no display device: its 64 KiB profile carries a byte console, and
  ADR 0074 gives it a host-rendered text terminal later. It declares only
  `--quiet`; `--kr16.headless` keeps its own meaning and is unrelated to this
  group.

`--display-backend` and `--scale` are **reserved** canonical names for host
presentation controls no VM implements. Neither is in `krcm::vmcli`, so neither
appears in the generated help or the schema document, and a binary that does not
declare one rejects it as an unknown option. A VM that adds one declares it in
its own `VmSpec`, and the family table promotes it in the same change as the
first implementation.

## Per-VM namespaced extensions

An option whose concept is not family-wide is namespaced `--<vm>.<name>`. A
foreign namespace is a named error, never an unknown-option shrug: passing a
kr16 option to kr232 says so.

### kr32

| Option | Value | Default | Replaces |
|---|---|---|---|
| `--kr32.os` | flag | off | `--os` |
| `--kr32.embedded` | flag | off | `--embedded` |
| `--kr32.bios <path>` | path | none | `--bios` |
| `--kr32.ram-size <bytes>` | size | `134217728` | `--ram-size` |
| `--kr32.fs-root <path>` | path | `.` | `--fs-root` |
| `--kr32.read-only` | flag | off | `--read-only` |
| `--kr32.quota <bytes>` | size | `1048576` | `--quota` |
| `--kr32.arg <value>` | text, repeatable | none | `--arg` |
| `--kr32.serial-input <text>` | text | none | `--serial-input` |
| `--kr32.trace-tail` | flag | off | `--trace-tail` |
| `--kr32.trace-leave` | flag | off | `--trace-leave` |
| `--kr32.trace-sp` | flag | off | `--trace-sp` |
| `--kr32.trace-fault` | flag | off | `--trace-fault` |

### kr16

| Option | Value | Default | Replaces |
|---|---|---|---|
| `--kr16.raw` | flag | off | `--raw` |
| `--kr16.bios <path>` | path | none | `--bios` |
| `--kr16.no-bios` | flag | off | `--no-bios` |
| `--kr16.realtime` | flag | off | `--realtime` |
| `--kr16.mhz <n>` | count | `1` | `--mhz` |
| `--kr16.fs-root <path>` | path | `sandbox` | `--fs-root` |
| `--kr16.fs-quota <bytes>` | size with K/M/G suffix | `5M` | `--fs-quota` |
| `--kr16.fs-readonly` | flag | off | `--fs-readonly` |
| `--kr16.no-host-fs` | flag | off | `--no-host-fs` |
| `--kr16.headless` | flag | off | `--headless`, `--line-input` |
| `--kr16.trace-syscalls` | flag | off | `--trace-syscalls` |
| `--kr16.interactive` | flag | off | `-i` (still unavailable) |

`--line-input` mapped to `--headless` because the current kr16 parser sets the
headless field for both; the old help text and the implementation disagreed, and
surface 1 keeps the implemented meaning and moves the spelling into the alias
list. `-i` was accepted and then rejected as "not available yet"; its canonical
name is reserved so the same message has a stable home.

### kr216

| Option | Value | Default | Replaces |
|---|---|---|---|
| `--kr216.display-dump` | flag | off | `--display-dump` |
| `--kr216.dump-disassembly` | flag | off | `--dump-disassembly` |

### kr232

| Option | Value | Default | Replaces |
|---|---|---|---|
| `--kr232.frame-hash` | flag | off | `--frame-hash` |
| `--kr232.transcript` | flag | off | `--transcript` |
| `--kr232.user <path>` | path | none | `--user` |

## The 49-spelling map

### Derivation

The count comes from reading the four current run parsers, not from this
document:

| Source | Distinct option spellings it parses |
|---|---|
| `kr232/src/main.cpp` (the `vm` loop) | 15 |
| `kr216/tools/kr216-emu/main.cpp` | 16 |
| `kr16/src/cli/commands.cpp` (`vm` command) | 28 |
| `kr32/src/cli/cli.cpp` (`vm` command) | 27 |
| **Distinct union** | **47** |
| plus `-h`, the short help form two parsers accept | 48 |
| plus `--version`, the version switch outside the run parser | **49** |

The `--` separator is grammar, not an option spelling, and is excluded. Global
subcommand names (`version`, `run`, `os`) are not spellings either. Thirty-three
of the 49 are deprecated aliases; fifteen are canonical long spellings whose
surface-1 name is the spelling itself; one is the `-h` short form. A row's VM
list names the binaries that accept the spelling today, in either position
(`<vm> --help` or inside the run command). The rows below mirror, row for row
and in the same order, the schema document's `spellings` array.

The four display names from the previous section were local extensions in the
kr232 and kr216 parsers when this map was derived. They are promoted to canonical
surface-1 names, which is why they have no row here: the map records *legacy*
spellings and their targets, and a promoted name has none. The surface-1
canonical name set is therefore 55 names: 25 core names (of which 15 are also
legacy spellings) and 30 per-VM extension names. The 49 map rows are the 15
canonical long spellings, the `-h` short form, and the 33 deprecated aliases.

### Canonical spellings (16)

| Old spelling | VM(s) | Surface-1 name | Status |
|---|---|---|---|
| `--trace` | kr32, kr16, kr232 | `--trace` | canonical |
| `--break` | all | `--break` | canonical |
| `--watch` | all | `--watch` | canonical |
| `--watch-fp` | all | `--watch-fp` | canonical |
| `--watch-page` | all | `--watch-page` | canonical |
| `--break-max` | all | `--break-max` | canonical |
| `--base` | kr32, kr16, kr232 | `--base` | canonical |
| `--console` | all | `--console` | canonical |
| `--symbols` | all | `--symbols` | canonical |
| `--max-steps` | all | `--max-steps` | canonical |
| `--display-input` | kr216, kr232 | `--display-input` | canonical |
| `--display-inputfile` | kr216, kr232 | `--display-inputfile` | canonical |
| `--help` | all | `--help` | canonical |
| `--stats` | kr32, kr16 | `--stats` | canonical |
| `--version` | kr32, kr16, kr232 | `--version` | canonical |
| `-h` | kr16, kr32 | `--help` | canonical short form |

### kr232 aliases (3)

| Old spelling | Surface-1 name | Status |
|---|---|---|
| `--frame-hash` | `--kr232.frame-hash` | deprecated |
| `--transcript` | `--kr232.transcript` | deprecated |
| `--user` | `--kr232.user` | deprecated |

### kr216 aliases (3)

| Old spelling | Surface-1 name | Status |
|---|---|---|
| `--max-instructions` | `--max-steps` | deprecated |
| `--display-dump` | `--kr216.display-dump` | deprecated |
| `--dump-disassembly` | `--kr216.dump-disassembly` | deprecated |

`--max-instructions` is exact: kr216 counts instructions, which is the unit
`--max-steps` keeps on that VM.

### kr16 aliases (12)

| Old spelling | Surface-1 name | Status |
|---|---|---|
| `--raw` | `--kr16.raw` | deprecated |
| `--no-bios` | `--kr16.no-bios` | deprecated |
| `--max-cycles` | `--max-steps` | deprecated |
| `--trace-syscalls` | `--kr16.trace-syscalls` | deprecated |
| `--realtime` | `--kr16.realtime` | deprecated |
| `--mhz` | `--kr16.mhz` | deprecated |
| `--fs-quota` | `--kr16.fs-quota` | deprecated |
| `--fs-readonly` | `--kr16.fs-readonly` | deprecated |
| `--no-host-fs` | `--kr16.no-host-fs` | deprecated |
| `--headless` | `--kr16.headless` | deprecated |
| `--line-input` | `--kr16.headless` | deprecated |
| `-i` | `--kr16.interactive` | deprecated |

### kr32 aliases (11)

| Old spelling | Surface-1 name | Status |
|---|---|---|
| `--os` | `--kr32.os` | deprecated |
| `--embedded` | `--kr32.embedded` | deprecated |
| `--ram-size` | `--kr32.ram-size` | deprecated |
| `--read-only` | `--kr32.read-only` | deprecated |
| `--quota` | `--kr32.quota` | deprecated |
| `--arg` | `--kr32.arg` | deprecated |
| `--serial-input` | `--kr32.serial-input` | deprecated |
| `--trace-tail` | `--kr32.trace-tail` | deprecated |
| `--trace-leave` | `--kr32.trace-leave` | deprecated |
| `--trace-sp` | `--kr32.trace-sp` | deprecated |
| `--trace-fault` | `--kr32.trace-fault` | deprecated |

### Shared and ambiguous spellings (4)

| Old spelling | VM(s) | Surface-1 name | Status |
|---|---|---|---|
| `--input` | all | kr32 `--console-input`; kr16 `--keyboard-inputfile`; kr216 `--console-input`; kr232 `--display-input` | deprecated |
| `--inputfile` | all | kr32 `--console-inputfile`; kr16 `--keyboard-inputfile`; kr216 `--console-inputfile`; kr232 `--display-inputfile` | deprecated |
| `--bios` | kr32, kr16 | kr32 `--kr32.bios`; kr16 `--kr16.bios` | deprecated |
| `--fs-root` | kr32, kr16 | kr32 `--kr32.fs-root`; kr16 `--kr16.fs-root` | deprecated |

Totals: 16 canonical + 33 deprecated = 49 rows. Each row resolves to exactly one
surface-1 name per VM; the ambiguous rows carry a per-VM target instead of a
single one.

### Deprecation policy

A deprecated spelling keeps its current meaning, prints one warning per
occurrence, and is removed **at the next major release** of the VM that owns it,
not immediately. The warning format is fixed:

```
<vm>: '<old>' is deprecated; use '<new>' (removed at next major release)
```

Each VM announces its removals in its own release notes. A removal deletes the
row from the VM's table and regenerates the schema golden; the surface version
stays 1 because the canonical grammar is unchanged, and the JSON document's
`schema_version` increments only if a field changes.

A canonical name with no legacy spelling — the display group, like
`--console-input` and `--exit-policy` — has nothing to deprecate: a VM adds it by
declaring it, and there is no alias row to remove later.

### Surface version rule

Surface 1 stays surface 1 when a change only **adds**: a canonical option, an
attached-value form, a per-VM extension, a new value word or a new schema field
that an old reader can ignore. Removing or renaming an option or changing a
value's meaning is a breaking change and takes a new surface number. Changing a
default is breaking for callers that omit the option; the owner applied the
2026-12-01 defaults (`--max-steps` to `0`, `--display` to `window`) at surface 1
and accepted that cost explicitly (ADR 0074 implementation decision 11). The
surface token and `schema_version` therefore stay at 1, and the compatibility
cost is recorded rather than versioned away: an existing harness that relied on
the implicit `1000000`-step bound passes a budget, and one that relied on an
omitted `--display` being headless passes `--display=null`. The display group's
own promotion was additive: it added names without removing one or changing an
existing line's meaning.

## Strict numeric validation

No option value is parsed by a bare `strtoul`/`strtoull` with the tail ignored.
The library's `parse_unsigned` and `parse_value` reject, with the position of
the first bad character:

- the empty value;
- any whitespace;
- a leading `+` or `-` (all values are unsigned);
- `0x` with no hexadecimal digit;
- a decimal value that is not all digits, or a hexadecimal value with a
  non-hex character after its digits;
- a value above the option's maximum (the diagnostic names the maximum);
- for `path` and `text`, an empty value;
- for `enum`, anything but one of the listed words (exact match).

A `size` value whose option allows the K/M/G suffix accepts one trailing suffix
letter, case-insensitively, and rejects a second one. kr16's `--kr16.fs-quota` is
the only option in surface 1 with `suffix: true`; its default `5M` is rendered as
text and never re-parsed.

The family parser validates the unsigned syntax and the family-wide maximum. An
address is validated by the VM against its own width (32-bit kr32/kr232, 16-bit
kr16/kr216) after that, because the width is a per-VM property.

### Diagnostic wording

Every diagnostic is one line, starts with `<vm>: `, and is built by
`krcm::vmcli::format_error`:

| Case | Text |
|---|---|
| missing image | `<vm>: vm needs an image path` |
| unknown option | `<vm>: unknown option '<x>'` |
| unknown option, close match | `<vm>: unknown option '<x>'; did you mean '<y>'?` |
| foreign namespace | `<vm>: '<x>' is a <other> option, not valid for <vm>` |
| missing value | `<vm>: option '<x>' needs a value (<placeholder>)` |
| empty value | `<vm>: invalid value for '<x>': '' (expected <kind>)` |
| sign | `<vm>: invalid value for '<x>': '-1' (a sign is not allowed)` |
| whitespace | `<vm>: invalid value for '<x>': ' 1' (whitespace is not allowed)` |
| `0x` without digits | `<vm>: invalid value for '<x>': '0x' (0x needs at least one hexadecimal digit)` |
| trailing junk | `<vm>: invalid value for '<x>': '12z' (unexpected character 'z')` |
| out of range | `<vm>: invalid value for '<x>': '...' (out of range: at most <max>)` |
| bad enum | `<vm>: invalid value for '<x>': 'strict' (expected one of legacy\|family)` |
| extra positional | `<vm>: unexpected argument '<x>'; the image is the only positional argument` |

The suggestion is the closest candidate within **two** Levenshtein edits
(insert, delete, substitute), ties broken by table order. Three edits stay
silent rather than guess, and no suggestion is made when the distance is as
large as the typed spelling itself (there is nothing in common to correct).
Candidates are the spellings the VM accepts, so a misspelled alias suggests the
alias and a misspelled canonical option suggests the canonical name.

A foreign namespace is named whether or not the other VM declares the option:
`--kr16.bogus` on kr32 is a kr16-option error. An unknown name inside the VM's
own namespace, or a namespace that does not exist, is an unknown option.

## Exit-code policy

Two policies, selected per invocation with `--exit-policy`.

**`legacy` is the default.** Each VM keeps the statuses its users and scripts
already read:

| VM | Budget exhausted | Host error | Usage | Trap | Guest status |
|---|---|---|---|---|---|
| kr32 | 1 | 1 | 2 | 1 | verbatim |
| kr16 | 124 | 1 | 2 | 1 | verbatim |
| kr216 | 3 | 2 | 2 | 4 | verbatim |
| kr232 | 0 | 2 | 2 | 1 | verbatim (full value) |

`legacy` is not a table the VMs share; it is each VM's current behavior,
recorded here so a script can be read against one document.

**`family` is opt-in.** Guest statuses pass through verbatim. A host-caused stop
maps to exactly one of three statuses, and nothing else:

| Condition | Status |
|---|---|
| `--max-steps` budget exhausted | 124 |
| host error: usage, unreadable image or symbol file, failed load | 125 |
| unhandled trap | 126 |

The possible collision is documented, not remapped: a guest that exits with 124,
125 or 126 is indistinguishable from the corresponding host stop under `family`.
A caller that must tell them apart uses `legacy`, or checks the status it passed
to the guest itself. A VM that adopts `family` must not use those three values
for anything else.

`krcm::vmcli` publishes `kLegacyExitPolicy`, `kFamilyExitPolicy` and the per-VM
`kFamilyExitCodes`; the schema document carries both.

## `--dump-schema`

Every VM's `--dump-schema` prints the same family document: all four `VmSpec`s,
the device table, the exit policies and the 49-row spelling map. The output is
byte-identical from any VM, so krdbg reads one document from any installed VM
binary instead of maintaining four option lists.

The document is stable: fixed key order, two-space indent, one trailing newline,
no timestamps, no absolute paths, no locale-dependent formatting. Its structure
is described by [vm-cli.schema.json](vm-cli.schema.json) and its bytes are
checked in at `tests/fixtures/vmcli/surface1.json`; the unit test compares the
generated document to that golden byte for byte. A schema change is a reviewed
diff of the golden, exactly like a compiler output golden.

Top-level shape:

```
{
  "schema": "krvm-surface-1",
  "schema_version": 1,
  "surface": "krvm surface 1",
  "grammar": "<vm> vm <image> [options] [-- guest args]",
  "alias_removal": "next major release",
  "devices": [ { "id", "name", "text_option", "file_option", "vms", "summary" } ],
  "exit_policy": {
    "default": "legacy",
    "family": { "guest": "verbatim", "budget": 124, "host_error": 125, "trap": 126 },
    "legacy": { "<vm>": { "budget", "host_error", "usage", "trap", "note" } }
  },
  "spellings": [
    { "spelling", "canonical", "deprecated", "vms", "targets", "note" }
  ],
  "vms": [
    {
      "id", "display_name", "image",
      "budget": { "option": "--max-steps", "unit": "instructions" },
      "legacy_exit": { "budget", "host_error", "usage", "trap", "note" },
      "options": [
        { "name", "class", "value", "default", "repeatable", "summary" }
      ]
    }
  ]
}
```

An option's `value` is `null` for a flag, and otherwise an object with `kind`
(`address`, `count`, `size`, `path`, `text`, `enum`), `placeholder`, `max` for a
numeric kind, `unit` when it has one, `enum` for the allowed words, and
`suffix: true` when a size accepts K/M/G.

The display group appears in each VM's `options` array with `"class": "core"` and
the per-VM support the core table publishes, so a consumer builds a launcher
control from the same document it reads for every other option: `--display` and
`--screenshot` on kr216 and kr232, `--display-source` on kr232, and `--quiet` on
all four. An option's `default` field is the value the table publishes:
`--max-steps` is `"0"` on all four and `--display` is `"window"` where it is
declared, so a launcher that omits either must show the no-limit budget and the
window presenter. Promoting the display group adds option objects only; it adds
no field to the document, and `spellings` stays 49 rows. The reserved
`--display-backend` and `--scale` names are absent because no VM declares them.

## Ownership

- **Each VM owns its table.** A VM's `VmSpec` (its extension list, its exit
  codes, its budget unit) is declared in that VM's repository against
  `krcm::vmcli` types; the table in this document and in `krcm::vmcli` is the
  reference it adopts. A VM that changes a per-VM default or adds an extension
  changes its own repository and this document in the same change.
- **KRCompiler owns the library.** `krcm::vmcli` (headers, model, parser, help,
  schema) and the golden live here; so does this document and
  [vm-cli.schema.json](vm-cli.schema.json).
- **krdbg consumes the schema.** It reads `--dump-schema` output for its
  launcher instead of hard-coding option lists, and it does not define a
  spelling of its own.
- A change to the grammar, a core name, a default, an exit status or the
  spelling map is a contract change: amend ADR 0074, update this document and
  regenerate the golden in the same change.

## Migration phases

| Phase | Work | Acceptance criteria |
|---|---|---|
| **P0** | Freeze the contract: this document, `docs/vm-cli.schema.json`, `krcm::vmcli`, the schema golden and the package-consumer test. | The library and its unit rows are green; the golden matches the generator; `find_package(krc-vmcli CONFIG REQUIRED)` works from a separate project; nothing in a VM repository changed. |
| **P1** | kr232 adopts first (ADR 0074, implementation decision 9). | `kr232 vm` parses through `krcm::vmcli`; `--help` and `--version` are generated; `--dump-schema` equals the golden; `--max-steps` is canonical and defaults to `0` (no limit); `--frame-hash`, `--transcript`, `--user` warn and work; `--input`/`--inputfile` resolve to display input; `--display`, `--display-source` and `--screenshot` present the committed framebuffer or terminal grid, a run with neither `--display` nor `--screenshot` opens a platform window, `--display=null` is headless, and a missing platform window is the named host error (125 under `family`); `--quiet` suppresses the warnings; unknown/foreign/typo diagnostics match the wording above; legacy exit codes unchanged. |
| **P2** | kr216 adopts (`kr216-emu` gains `vm`). | `--max-instructions` warns and maps to `--max-steps`; `--input`/`--inputfile` map to console input; `--display-dump`/`--dump-disassembly` are namespaced; `--display` and `--screenshot` present the text display, a run with neither opens a platform window, `--display=null` is headless, and a missing platform window is the named host error (125 under `family`); `--help`, `--version`, `--dump-schema` exist; legacy statuses 3/4 unchanged; `--exit-policy family` reproduced in a failure test. |
| **P3** | kr32 adopts. | `--os`, `--embedded`, `--bios`, `--ram-size`, `--fs-root`, `--read-only`, `--quota`, `--arg`, `--serial-input`, the four `--trace-*` switches are namespaced and warned; `--input`/`--inputfile` map to console input; legacy exit codes unchanged. |
| **P4** | kr16 adopts. | `--max-cycles` warns and maps to `--max-steps`, whose unit stays cycles; `--input`/`--inputfile` map to keyboard input and imply `--console` as today; `--raw`, `--bios`, `--no-bios`, `--realtime`, `--mhz`, the filesystem switches, `--headless`/`--line-input`, `--trace-syscalls` and `-i` are namespaced and warned; legacy statuses unchanged. |
| **P5** | krdbg's launcher consumes the schema. | The launcher builds its run dialog from `--dump-schema` with no per-VM option list of its own; a conformance test feeds it the golden and checks every control it builds names a declared option. |
| **P6** | Close the deprecation window at the next major. | The 33 deprecated spellings no longer parse and their rows leave the map; release notes in each VM repository announce the removal; the golden is regenerated; `kSurface` stays 1 and `schema_version` increments only if a field changed. |

P0 is this change. P1–P4 are one workstream per VM repository and must not edit
another VM's tree; P5 is a krdbg change; P6 is a family release action. Each
phase takes the batch family gate practice of its own repository; this contract
adds no gate of its own.
