# Plan — word-only MMIO and split serial RX/TX

**Written:** 2026-12-22T17:10:34-08:00
**Status:** owner-approved direction; planning only, no code changed.
**Owner ruling:** 2026-12-22T17:09:14-08:00 in [MASTER-CODE-REVIEW.md](MASTER-CODE-REVIEW.md#owner-rulings).
**Shared task:** task-11.

Device registers must be accessed at the VM's native device-register width only.
Narrow accesses must not be synthesized by read-modify-write. For 32-bit register
families, byte/halfword accesses to the register window trap; for kr216's 16-bit
registers, only an aligned 16-bit access is defined. Separately, serial RX and TX
become distinct registers so a write never performs the consuming read.

## Per-VM verdict

| VM | Register width | Change |
|---|---|---|
| kr32 | 32-bit word | Needs ABI + handler change. Serial becomes RX `0x00`, STATUS `0x04`, PEEK `0x08`, TX `0x0C`. Only aligned 32-bit register-window access is defined; narrower/unaligned accesses trap `#GP` (vector 5). The 32 MiB VRAM aperture stays byte/halfword addressable. |
| kr232 | 32-bit word | Already compliant. `Devices::decode` rejects non-word/unaligned accesses as `MisShaped` → vector 4; console already has separate `OUT 0x00` / `IN 0x04` / `STATUS 0x08`. Add machine-level regression tests only; no register ABI or handler change. |
| kr216 | 16-bit word | Needs code + ISA clarification. `0xFF00`–`0xFF7F` becomes aligned 16-bit-only: byte, odd, unlisted, 32-bit and 64-bit accesses trap vector 4 (`#ADDR`). `OUT 0xFF00`, `IN 0xFF02`, `STATUS 0xFF04` are already separate — no offset change. A 16-bit access calls the 16-bit handler once instead of splitting into two byte accesses. |

No shipping code exists outside this tree. Every in-tree guest runtime, startup
source, header, example, fixture and test that accesses the serial/MMIO windows
must be updated in the same change.

## kr32 details

Current relevant paths:

- `vm/kr32/include/kr32/core/devices.h` — serial constants, `DeviceBus::read32/write32`; the bus has no read8/write8.
- `vm/kr32/src/core/devices.cpp` — `SerialDevice::read/write` currently shares `Data=0x00`; device dispatch.
- `vm/kr32/src/core/machine.cpp` — `read_physical8`/`write_physical8` synthesize byte access by read32-modify-write32; 16-bit paths are two bytes. `read/write_virtual32` pass the address directly to `read/write_physical32` without an alignment check.

Proposed serial ABI (base `0xFFF05000`):

| Offset | Name | Read | Write |
|---|---|---|---|
| `0x00` | RX | Pop one byte from RX; refill/return 0 when empty (current Data read). | Ignored, no transmit (recommended); or trap — see open points. |
| `0x04` | STATUS | RX-ready bit 0, TX-ready bit 1, overrun bit 2. | Bit 2 clears overrun (W1C); others ignored. |
| `0x08` | PEEK | Next RX byte without consuming; `0xFFFFFFFF` when empty; no refill. | Ignored; no consume. |
| `0x0C` | TX | Returns 0. | Append the low 8 bits to the output stream; does not touch RX. |

Register-window rule (`0xFFF00000`–`0xFFFEFFFF`): only aligned 32-bit accesses at
defined register offsets are valid (the three default-zero pages keep their
documented unknown-offset exception). Any 8/16-bit access, unaligned 32-bit
access, or access crossing the window boundary traps `#GP` (vector 5, code 0,
`Fault.address` = virtual address, `width` = 1/2/4, `write` set for stores) with
no device handler invoked and no side effect. The VRAM aperture
`0xFC000000`–`0xFDFFFFFF` is separate and must stay byte/halfword addressable;
do not use the broad `DeviceBus::contains()` as the trap predicate — add a
register-window predicate.

Implementation sites:

1. `devices.h`: rename `Data` to `Rx`, add `Tx=0x0C`; add a register-window
   predicate distinct from `contains()`, or an equivalent explicit range check.
2. `devices.cpp`: update `SerialDevice::read/write`; guard device-bus register
   offsets for alignment/width while leaving the aperture branch untouched.
3. `machine.cpp`: reject register-window accesses in `read/write_physical8`
   (and 16) before `devices_->read32`; in `read/write_physical32` require alignment
   and a full word before dispatch; page-crossing 32-bit virtual falls back to
   byte accesses so the new check traps without a partial side effect. The check
   must precede any device call in `write_physical8`.
4. Guest source: `vm/kr32/kr32os/kernel/mmio.h` gains four `volatile unsigned int`
   members RX/STATUS/PEEK/TX; `console.c` uses `serial->tx` for transmit and
   `serial->rx` for receive. All other MMIO sources already use 32-bit fields.
5. Debugger: `kr32_adapter.cpp` memory view uses `Machine::read8/write8`; after
   the trap it will fail on device-window addresses. Recommend switching to raw
   RAM/ROM reads like kr232 or documenting that the memory pane excludes MMIO;
   do not re-enable narrow RMW for the debugger.

Tests: add `vm/kr32/tests/unit/test_serial.cpp` (registered in
`vm/kr32/tests/CMakeLists.txt`). Cover aligned word reads/writes, RX pop, TX
output, STATUS/PEEK/overrun; byte/16-bit/unaligned access traps with correct
vector, address, width and direction and leaves RX/TX/timer/keyboard/framebuffer
state unchanged; a byte write at old DATA+1..3 does not consume or transmit; a
32-bit write at old offset 0 does not transmit; aperture byte access still works;
block/graphics/terminal command and W1C registers are not touched by rejected
byte writes. The host-side serial API is unchanged.

## kr232 details

Already word-only and split: `vm/kr232/src/devices.cpp` `Devices::decode` demands
width 4 and 4-byte alignment (`MisShaped` otherwise); `Machine::load_raw/store_raw`
converts that to the address-error trap; ISA/device docs already state it.
Console page 2 already has separate OUT/IN/STATUS; the "serial tty" page 5 is
planned/reserved and not a second console.

Audit: all guest MMIO sources and fixtures use 32-bit accesses. Existing
`test_devices.cpp` covers `MisShaped` and console direction. Only add missing
machine-level tests: kernel byte/halfword/unaligned device access traps vector 4
with no side effect, and user-mode byte access gets protection vector 8 before
shape; assert no console output / no IN consume. No production ABI change or
golden regeneration.

## kr216 details

I/O window `0xFF00`–`0xFF7F`, native registers 16 bits at 2-byte offsets. Current
`read8_impl`/`write8_impl` route into I/O and mask odd addresses; `read16_impl`/
`write16_impl` split into two byte operations; 32/64-bit compose more. Thus a byte
read of `0xFF03` consumes input, a byte store to `0xFF21` halts, `0xFF23` resets;
a word store to OUT emits low byte plus NUL.

Target: only an aligned 16-bit access at a listed even address is valid. Any
8-bit, odd, unlisted, 32-bit or 64-bit access whose span touches the I/O window
traps AddressError (vector 4) with the requested base address, width 1/2/4/8 and
write/fetch flags, before any side effect. Implement:

1. `read8_impl`/`write8_impl` return false for the whole I/O window (delete the
   byte I/O helpers); makes byte fetch trap too.
2. `read16_impl`/`write16_impl`: if the span intersects I/O, require wholly
   inside, even; call the 16-bit handler once. Partial overlap/odd → trap.
3. `read32/write32/read64/write64`: reject up front if the span overlaps I/O
   (use 32-bit arithmetic), so FP 32/64-bit accesses cannot compose 16-bit commands.
4. `execute_one` fetch keeps using read8; fetch from I/O now traps.
   Raw `read_memory/write_memory` debugger access is unchanged.

Guest code already uses separate OUT/IN/STATUS and no direct MMIO in runtime,
examples or fixtures. Existing semantic test to change: `machine_test.cpp` byte
store to `0xFF22` expecting reset must now expect AddressError with no reset;
keep the word reset test. Extend `traps_test.cpp` with byte/odd/wide cases and
direction/width assertions. Node: krc encoder tests mention 0xFF00 but execute
nothing; display test passes 0xFF00 as a pointer to SYS5, not an MMIO access.

Docs: `kr216-isa.md` must state the aligned-16-bit rule and one-byte OUT/IN
semantics; ISA is frozen 1.0 with a version table, so add a revision/erratum.
Update `KR216ProgrammersReference.md` (remove "split into two byte accesses",
update the 16-bit access paragraph and deviation row). `kr216-impl.md` gets a new
dated entry. No image/SYS/instruction version changes.

## Other dual-purpose, W1C and command registers

The word-only rule closes the implicit-RMW hazard for all of them (narrow
accesses never reach a handler, so cannot pop, partially write, execute or clear
W1C bits). It does not remove intentional native-width side effects. It is not
sufficient for kr32 serial `DATA` because both read and write are meaningful and
destructive at the same offset — that one needs the RX/TX split.

- kr32: timer CONTROL/RELOAD/STATUS W1C; block COMMAND starts DMA and STATUS
  W1C; console debug DATA read-last/write-emit (non-consuming); keyboard DATA
  read pops and STATUS W1C; framebuffer WIDTH updates STRIDE, STATUS W1C, FLIP
  command; terminal DATA/COMMAND WO; graphics DOORBELL WO, STATUS W1C.
- kr232: timer RELOAD also loads COUNT and STATUS W1C; block COMMAND WO; console
  OUT/IN/STATUS; framebuffer WIDTH/STATUS/FLIP; keyboard DATA/STATUS; terminal
  DATA/COMMAND; graphics DOORBELL/STATUS; system HALT/RESET WO; blitter CONTROL/
  STATUS W1C. All already word-only.
- kr216: OUT WO, IN consume, STATUS RO, timer RW, system HALT/RESET WO,
  cycle counters RO. Already separate RX/TX; direct 16-bit dispatch makes each
  architectural register one operation.

## Open points / owner choices before coding

1. kr32 32-bit write to old `RX` (offset 0x00): ignore (recommended family
   convention, silent migration) or trap `#GP` (loud migration). All in-tree
   writers are updated either way.
2. Debugger memory pane handling for the kr32 register window once narrow
   read8/write8 traps (raw view like kr232 or separate side-effect-free viewer).
3. Version/release wording for the breaking kr32 device-contract change; no
   separate device version field exists.
4. kr32 `validate_virtual_range`/host `copy_memory` still consider the device
   window addressable; byte-copy host paths will now fail at the first narrow
   access. Out of scope unless the owner wants device-window rejection there.

## Verification after implementation

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target kr32_tests kr232_tests kr216_machine_test kr216_traps_test kr216_display_test

ctest --preset windows-msvc-debug -R "^kr32_unit_test_test_(machine|serial|terminal|graphics|block_dma|adapter_display)$|^kr232_unit$|^kr216_(machine|traps|display)$"
```

Update `scripts/row-counts.tsv` if a new row is added (`kr32_unit_test_test_serial`).
Then the full host gate and, because the default CMake no longer builds the
retained kr32OS, rebuild it manually (`vm/kr32/kr32os/build.ps1 -Krc ... -Out ...`)
to catch source changes. No kr232/kr216 golden hashes should change; there is no
checked-in kr32OS golden, so do not normalise a changed image.
