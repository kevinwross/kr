#!/usr/bin/env python3
"""Measure the kr232 register allocator on a fixed corpus.

The corpus is deliberately small and fixed so an allocator change can be judged
on the same code every time.  Each unit is compiled for kr232 at the requested
optimisation levels and four primary numbers are recorded:

    instructions   assembly instruction lines (the same count
                   scripts/measure-code-size.py uses)
    text_bytes     sum of the KRO .text payload sizes; a function's byte size
                   is the distance between its assembler ``.L<symbol>.begin``
                   and ``.L<symbol>.end`` labels, and the function sizes sum to
                   the file's text bytes
    frame_bytes    the frame in the emitted ``enter #N``, cross-checked against
                   both the ``.debug_function`` record and ``--dump-stats``
    vm_steps       the retired-instruction count of the runnable image
                   (``kr232 vm --stats``; the VM reports it as ``steps``)

Allocator signals are counted in the same assembly output: callee-saved
save/restore instructions, references to the saved home registers (reuse),
frame loads/stores, direct folded stores through an allocated base versus the
indirect fallback, and binary ALU results threaded into a home register versus
the R6 fallback.  They are proxies for the allocator's cost model, not a
substitute for reading the IR; the definitions are beside ``analyse_body``.

Two properties of the emitted code matter when reading the signals:

* A function with a landing pad saves the whole callee-saved set
  (R8/R9/R10/R12) even when it allocates none of them; ``eh_fn`` marks those
  functions, whose saves/restores and four saved words are an EH floor rather
  than an allocation cost.  ``home_refs`` counts only the saved registers that
  are not the address scratch.
* The address scratch is R7 at the current tip and R8 at the 3680af8 baseline
  (which also had R7 as a free pointer temporary and R3 as a caller-saved
  home).  The script picks the scratch per unit: an R8 saved by a non-EH
  function means R8 is an allocated home, while stores based on R8 with no
  such save mean R8 is the scratch.  The choice is written to the ``scratch``
  column.  Even with that, the 3680af8 signal columns are indicative only: its
  home pool, EH saves and caller-saved registers differ from the tip's, so
  compare instructions, bytes, frames and steps first.

Corpus
------

    balanced-tree   vm/kr232/examples/balanced-tree.cpp -- whole file plus
                    BalancedTree::insert and its EngineerTree/IntegerTree
                    clones (virtual dispatch, recursion, malloc/free, printf)
    string          krc/tests/fixtures/c/string_mutation_search.cpp
                    (<string>: append, find, compare, temporaries)
    vector          krc/tests/fixtures/c/vector_insert_erase.cpp
                    (<vector>: insert/erase, a record element whose copy
                    assignment and destructor run; exercises the folded-store
                    base-liveness path)
    startrekng      krc/examples/startrekng -- nine C++ units compiled and
                    linked as one image; the static totals are the sum of the
                    nine units and exclude the runtime
    kernel-blit     vm/kr232/tests/fixtures/kernel-blit.c -- a kernel-mode
                    image (program + crt0, no kernel, no libc); runnable
    display         krc/targets/kr232/runtime/display.c -- a kernel-mode
                    runtime driver; static only (it issues the SYS 5 display
                    hypercall and is not standalone-runnable)

VM runs
-------

The runnable images link the program objects with the current kr232 runtime
(``crt0.s``, ``libc_full.c``, ``fileio_full.s``, ``eh.s``) because the full
runtime puts calls out of the short-call range: every program unit is compiled
with ``--far-calls`` for the image even though the static measurements use the
default (no ``--far-calls``) command that ``scripts/measure-code-size.py`` uses.
``--far-calls`` widens call relocations, so it changes KRO text bytes while the
assembly instruction lines stay identical; mixing the two byte counts would
compare different objects.  The runtime objects are not part of any static
total.

The kernel-blit image is the kernel-mode recipe from the VM tests: program
compiled without ``--far-calls``, linked with the matching short-call crt0.

For a historical compiler, pass ``--krc <old> --image-krc <current>``: the
program units are compiled by ``--krc`` (the compiler being measured) and the
runtime, crt0 and image are built by ``--image-krc``.  This is required for the
3680af8 baseline because the current VM refuses images whose container ABI
version is not 3; pairing the historical program objects with the current
runtime keeps the VM step comparison about the program code and is recorded in
``toolchain.txt``.  The static rows are compiled purely by ``--krc``.

Every number is read from the emitted artefact, not from the IR: ``--dump-stats``
reports IR instructions and blocks, which are a different unit, and its frame
column is used only as a cross-check of the emitted frame.  The kr232 listing
(``-c -l``) is deliberately not used: it interleaves debug directives with code
rows and mislabels instruction bytes (see docs/code-size.md).

Usage
-----

    python scripts/measure-kr232-allocator.py
    python scripts/measure-kr232-allocator.py --tag baseline-45d4f47
    python scripts/measure-kr232-allocator.py --compare-to build/local-alloc-measure/baseline/summary.tsv
    python scripts/measure-kr232-allocator.py --compare-to scripts/kr232-allocator-baseline.tsv
    python scripts/measure-kr232-allocator.py --groups balanced-tree --opts=-O2
    python scripts/measure-kr232-allocator.py --no-vm
    python scripts/measure-kr232-allocator.py --krc <old-krc> --image-krc <tip-krc> --tag prealloc-3680af8

``scripts/measure-kr232-allocator.ps1`` is a thin PowerShell wrapper for the
same script.

Outputs under ``<work>/<tag>/`` are deterministic: ``raw/static/<opt>/`` holds
the assembly, KRO object and ``--dump-stats`` output per unit;
``raw/images/<opt>/<group>/`` holds the image inputs, image and ``vm.txt``;
``summary.tsv`` holds the file/function/group rows the table prints;
``functions.tsv`` holds every emitted function; ``commands.txt`` holds every
command run; ``toolchain.txt`` records the binaries, hashes and git state.

``--compare-to`` loads a previous ``summary.tsv`` (and the sibling
``functions.tsv`` when present, as in a run directory) and adds ``d_*`` delta
columns to both tables and both TSVs.  A summary-only baseline such as
``scripts/kr232-allocator-baseline.tsv`` compares the summary rows and skips
the per-function deltas.  A delta is ``current - baseline``.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import shlex
import shutil
import struct
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DEFAULT_WORK = "build/local-alloc-measure"
CORPUS_OPTS = ("-O2", "-O1")

# The fixed corpus.  ``primary`` marks the rows the default table prints;
# ``--all-rows`` adds the StartrekNG units and the BalancedTree::insert clones.
# ``functions`` names the functions reported as their own row in summary.tsv;
# every function is always written to functions.tsv.
CORPUS = [
    {
        "name": "balanced-tree",
        "title": "balanced-tree.cpp (C++ AVL tree)",
        "units": [
            {
                "row": "balanced-tree",
                "source": "vm/kr232/examples/balanced-tree.cpp",
                "primary": True,
                "functions": [
                    {
                        "row": "balanced-tree.insert",
                        "symbol": "BalancedTree_insert",
                        "display": "BalancedTree::insert",
                        "primary": True,
                    },
                    {
                        "row": "balanced-tree.insert.EngineerTree",
                        "symbol": "EngineerTree_insert",
                        "display": "BalancedTree::insert (EngineerTree clone)",
                        "primary": False,
                    },
                    {
                        "row": "balanced-tree.insert.IntegerTree",
                        "symbol": "IntegerTree_insert",
                        "display": "BalancedTree::insert (IntegerTree clone)",
                        "primary": False,
                    },
                ],
            }
        ],
        "total": None,
        "image": {
            "name": "balanced-tree",
            "rows": ["balanced-tree"],
            "runtime": "libc",
            "expected_status": 0,
            "max_steps": 5_000_000,
            "far_program": True,
            "crt0_far": True,
        },
    },
    {
        "name": "string",
        "title": "string_mutation_search.cpp (<string>)",
        "units": [
            {
                "row": "string",
                "source": "krc/tests/fixtures/c/string_mutation_search.cpp",
                "primary": True,
                "functions": [],
            }
        ],
        "total": None,
        "image": {
            "name": "string",
            "rows": ["string"],
            "runtime": "libc",
            "expected_status": 42,
            "max_steps": 5_000_000,
            "far_program": True,
            "crt0_far": True,
        },
    },
    {
        "name": "vector",
        "title": "vector_insert_erase.cpp (<vector>)",
        "units": [
            {
                "row": "vector",
                "source": "krc/tests/fixtures/c/vector_insert_erase.cpp",
                "primary": True,
                "functions": [],
            }
        ],
        "total": None,
        "image": {
            "name": "vector",
            "rows": ["vector"],
            "runtime": "libc",
            "expected_status": 42,
            "max_steps": 5_000_000,
            "far_program": True,
            "crt0_far": True,
        },
    },
    {
        "name": "startrekng",
        "title": "startrekng (nine C++ units, scripted image)",
        "units": [
            {
                "row": f"startrekng.{unit}",
                "source": f"krc/examples/startrekng/{unit}.cpp",
                "primary": False,
                "functions": [],
            }
            for unit in (
                "console",
                "geometry",
                "galaxy",
                "ship",
                "scanner",
                "weapons",
                "computer",
                "game",
                "main_script",
            )
        ],
        "total": {"row": "startrekng", "primary": True},
        "image": {
            "name": "startrekng",
            "rows": [
                "startrekng.console",
                "startrekng.geometry",
                "startrekng.galaxy",
                "startrekng.ship",
                "startrekng.scanner",
                "startrekng.weapons",
                "startrekng.computer",
                "startrekng.game",
                "startrekng.main_script",
            ],
            "runtime": "libc",
            "expected_status": 0,
            "max_steps": 20_000_000,
            "far_program": True,
            "crt0_far": True,
        },
    },
    {
        "name": "kernel-blit",
        "title": "kernel-blit.c (kernel-mode image, no kernel or libc)",
        "units": [
            {
                "row": "kernel-blit",
                "source": "vm/kr232/tests/fixtures/kernel-blit.c",
                "primary": True,
                "functions": [],
            }
        ],
        "total": None,
        "image": {
            "name": "kernel-blit",
            "rows": ["kernel-blit"],
            "runtime": "none",
            "expected_status": 0,
            "max_steps": 200_000,
            "far_program": False,
            "crt0_far": False,
        },
    },
    {
        "name": "runtime-display",
        "title": "display.c (kr232 kernel-mode runtime driver)",
        "units": [
            {
                "row": "display",
                "source": "krc/targets/kr232/runtime/display.c",
                "primary": True,
                "functions": [],
            }
        ],
        "total": None,
        "image": None,
    },
]

# ---------------------------------------------------------------------------
# command and path helpers
# ---------------------------------------------------------------------------


class ToolError(RuntimeError):
    """A tool or corpus error: exit status 2."""


class Measurement:
    def __init__(self, options: argparse.Namespace, work: Path, tag: str, opts: list[str]):
        self.options = options
        self.work = work
        self.tag = tag
        self.tag_dir = work / tag
        self.opts = opts
        self.commands: list[str] = []
        self.failures: list[tuple[str, str]] = []
        self.krc = options.krc
        self.image_krc = options.image_krc or options.krc
        self.vm = options.vm
        self.sysroot = REPO / options.sysroot if not Path(options.sysroot).is_absolute() else Path(options.sysroot)
        self.runtime_dir = (
            REPO / options.runtime_dir if not Path(options.runtime_dir).is_absolute() else Path(options.runtime_dir)
        )
        self.runtime_cache: dict[tuple[str, str], dict[str, Path]] = {}

    # -- paths ---------------------------------------------------------
    def rel(self, path: Path | str) -> str:
        candidate = Path(path)
        if not candidate.is_absolute():
            candidate = REPO / candidate
        try:
            return candidate.resolve().relative_to(REPO).as_posix()
        except ValueError:
            return candidate.resolve().as_posix()

    def fail(self, row: str, message: str) -> None:
        self.failures.append((row, message))

    # -- process execution --------------------------------------------
    def run(self, argv: list[object], row: str, what: str) -> subprocess.CompletedProcess:
        text = [str(value) for value in argv]
        self.commands.append(shlex.join(self.rel_tool(arg) for arg in text))
        try:
            result = subprocess.run(
                text,
                cwd=REPO,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
        except OSError as error:
            raise ToolError(f"{what}: cannot run {text[0]}: {error}") from error
        if result.returncode != 0:
            raise ToolError(
                f"{what} failed for {row} (exit {result.returncode}):\n"
                f"  command: {text}\n"
                f"  stdout: {result.stdout.strip()}\n"
                f"  stderr: {result.stderr.strip()}"
            )
        return result

    def rel_tool(self, arg: str) -> str:
        if any(sep in arg for sep in ("/", "\\")):
            try:
                path = Path(arg)
                if not path.is_absolute():
                    path = REPO / path
                if path.exists():
                    return self.rel(path)
            except OSError:
                pass
        return arg

    def write_text(self, path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    # -- static compile ------------------------------------------------
    def compile_static(self, row: str, source: str, opt: str, far_calls: bool = False) -> tuple[Path, Path, Path]:
        stem = row.replace("/", "_")
        directory = self.tag_dir / "raw" / "static" / opt.lstrip("-")
        directory.mkdir(parents=True, exist_ok=True)
        assembly = directory / f"{stem}.s"
        obj = directory / f"{stem}.kro"
        stats = directory / f"{stem}.dumpstats.txt"
        common = [
            self.krc,
            "--target=kr232",
            f"--sysroot={self.rel(self.sysroot)}",
            opt,
        ]
        if far_calls:
            common.append("--far-calls")
        self.run(common + ["-S", source, "-o", self.rel(assembly)], row, f"compile -S {source} {opt}")
        self.run(common + ["-c", source, "-o", self.rel(obj)], row, f"compile -c {source} {opt}")
        result = self.run(common + ["--dump-stats", source], row, f"--dump-stats {source} {opt}")
        self.write_text(stats, result.stdout)
        return assembly, obj, stats

    # -- runtime / image build ----------------------------------------
    def runtime_objects(self, opt: str, crt0_far: bool, runtime: str) -> dict[str, Path]:
        key = (opt, f"{runtime}:{'far' if crt0_far else 'short'}")
        if key in self.runtime_cache:
            return self.runtime_cache[key]
        directory = self.tag_dir / "raw" / "images" / opt.lstrip("-") / "runtime"
        directory.mkdir(parents=True, exist_ok=True)
        objects: dict[str, Path] = {}

        def build(name: str, source: str, far: bool) -> Path:
            out = directory / f"{name}.kro"
            argv: list[object] = [
                self.image_krc,
                "--target=kr232",
                f"--sysroot={self.rel(self.sysroot)}",
                opt,
            ]
            if far:
                argv.append("--far-calls")
            argv += ["-c", self.rel(source), "-o", self.rel(out)]
            self.run(argv, f"runtime/{name}", f"runtime compile {name} {opt}")
            return out

        crt0_source = self.runtime_dir / "crt0.s"
        if not crt0_source.is_file():
            raise ToolError(f"runtime file missing: {crt0_source}")
        objects["crt0"] = build(
            "crt0-far" if crt0_far else "crt0-short", str(crt0_source), crt0_far
        )
        if runtime == "libc":
            for name, filename, far in (
                ("libc_full", "libc_full.c", True),
                ("fileio_full", "fileio_full.s", True),
                ("eh", "eh.s", True),
            ):
                source = self.runtime_dir / filename
                if not source.is_file():
                    raise ToolError(f"runtime file missing: {source}")
                objects[name] = build(name, str(source), far)
        self.runtime_cache[key] = objects
        return objects

    def run_image(self, group: dict, units: list[dict], opt: str) -> dict:
        image = group["image"]
        directory = self.tag_dir / "raw" / "images" / opt.lstrip("-") / image["name"]
        directory.mkdir(parents=True, exist_ok=True)
        runtime = self.runtime_objects(opt, image["crt0_far"], image["runtime"])
        program_objects: list[Path] = []
        for row in image["rows"]:
            unit = next(unit for unit in units if unit["row"] == row)
            out = directory / f"{row}.image.kro"
            argv: list[object] = [
                self.krc,
                "--target=kr232",
                f"--sysroot={self.rel(self.sysroot)}",
                opt,
            ]
            if image["far_program"]:
                argv.append("--far-calls")
            argv += ["-c", unit["source"], "-o", self.rel(out)]
            self.run(argv, row, f"image compile {unit['source']} {opt}")
            program_objects.append(out)

        target = directory / f"{image['name']}.kr232"
        if image["runtime"] == "libc":
            link_inputs: list[Path] = [
                runtime["crt0"],
                *program_objects,
                runtime["libc_full"],
                runtime["fileio_full"],
                runtime["eh"],
            ]
        else:
            link_inputs = [*program_objects, runtime["crt0"]]
        argv = [
            self.image_krc,
            "image",
            "--target=kr232",
            "--entry=_start",
            *(self.rel(path) for path in link_inputs),
            "-o",
            self.rel(target),
        ]
        self.run(argv, image["name"], f"link image {image['name']} {opt}")

        vm_command = [
            self.vm,
            "vm",
            self.rel(target),
            "--max-steps",
            str(image["max_steps"]),
            "--display",
            "null",
            "--stats",
        ]
        self.commands.append(shlex.join(self.rel_tool(arg) for arg in vm_command))
        try:
            result = subprocess.run(
                [str(value) for value in vm_command],
                cwd=REPO,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
        except OSError as error:
            raise ToolError(f"cannot run vm {self.vm}: {error}") from error
        combined = result.stdout
        if result.stderr:
            combined += result.stderr
        vm_path = directory / "vm.txt"
        self.write_text(vm_path, combined)

        expected = int(image["expected_status"])
        halted = re.search(r"halted status (\d+) after (\d+) steps", combined)
        stats = re.search(
            r"stats: instructions=(\d+) cycles=(\d+) traps=(\d+) steps=(\d+)", combined
        )
        record = {
            "path": target,
            "vm_text": combined,
            "steps": "",
            "status": "",
            "expected": str(expected),
            "check": "ok",
            "problems": [],
        }
        if halted is None:
            record["check"] = "fail"
            record["problems"].append("vm did not halt (no 'halted status' line)")
            if stats is not None:
                record["steps"] = stats.group(4)
            return record
        status = int(halted.group(1))
        halt_steps = int(halted.group(2))
        record["status"] = str(status)
        if stats is None:
            record["check"] = "fail"
            record["problems"].append("vm output has no --stats line")
            record["steps"] = str(halt_steps)
            return record
        stats_steps = int(stats.group(4))
        record["steps"] = str(stats_steps)
        if status != expected:
            record["check"] = "fail"
            record["problems"].append(f"status {status}, expected {expected}")
        if halt_steps != stats_steps:
            record["check"] = "fail"
            record["problems"].append(
                f"halted line says {halt_steps} steps, stats says {stats_steps}"
            )
        if stats.group(1) != "0" or stats.group(2) != "0":
            record["problems"].append(
                "note: --stats reports instructions=0 cycles=0; the VM does not fill those fields"
            )
        return record


# ---------------------------------------------------------------------------
# assembly, KRO and dump-stats readers
# ---------------------------------------------------------------------------

SAVE_RE = re.compile(r"^st\s+\[r13-(\d+)\],\s*r(8|9|10|12)$")
RESTORE_RE = re.compile(r"^ld\s+r(8|9|10|12),\s*\[r13-(\d+)\]$")
STORE_RE = re.compile(r"^(st|stb|sth|fst)\b")
LOAD_RE = re.compile(r"^(ld|ldb|ldbu|ldh|ldhu|fld)\b")
MEMORY_RE = re.compile(r"\[r(\d+)(?:[+-]\d+)?\]")
BINARY_RE = re.compile(
    r"^(add|sub|mul|div|divs|and|or|xor|shl|shr|sar)\s+r(\d+),\s*r(\d+)$"
)
# Registers a kr232 value can live in. R3 was a caller-saved home in the
# 3680af8 baseline and is the second-operand scratch now; the address scratch
# register itself is excluded per unit by choose_scratch().
ALLOCATABLE_HOMES = frozenset((2, 3, 4, 5, 8, 9, 10, 12))
ENTER_RE = re.compile(r"^enter\s+#(\d+),\s*#(\d+)$")
REGISTER_RE = re.compile(r"\br(8|9|10|12)\b")
EH_CALL_RE = re.compile(r"\bcall\s+(_Unwind_Resume|__krc_eh_terminate)\b")


def stripped(raw: str) -> str:
    """One assembly line without its comment or surrounding whitespace."""
    return raw.split(";", 1)[0].split("//", 1)[0].strip()


def is_instruction(line: str) -> bool:
    return bool(line) and not line.startswith(".") and not line.startswith("#") and not line.endswith(":")


def count_instructions(text: str) -> int:
    return sum(1 for raw in text.splitlines() if is_instruction(stripped(raw)))


def prologue(body: list[str]) -> tuple[list[tuple[int, int]], set[int], int]:
    """Return the callee-saved saves, their indices, and the EH marker.

    The emitter writes every save directly after ENTER, before any other
    instruction, so the prologue is the initial run of save stores.
    """
    saves: list[tuple[int, int]] = []  # (register, frame offset)
    save_indices: set[int] = set()
    for index, instruction in enumerate(body):
        match = SAVE_RE.match(instruction)
        if match is None:
            break
        saves.append((int(match.group(2)), int(match.group(1))))
        save_indices.add(index)
    eh = int(any(EH_CALL_RE.search(instruction) for instruction in body))
    return saves, save_indices, eh


def choose_scratch(functions: list[dict]) -> int:
    """Pick the address scratch register for this compiler generation.

    At the current tip R7 is the address scratch and R8 is a callee-saved
    allocator home; at the 3680af8 baseline R8 is the scratch (R7 is a free
    pointer temporary) and R8 is not allocated. An allocated R8 appears as a
    non-EH prologue save; a scratch R8 appears as the base of a store. With
    neither signal R7 is assumed.
    """
    r8_saved = False
    r8_store = False
    for function in functions:
        body = function["body"]
        saves, _indices, eh = prologue(body)
        if not eh and any(register == 8 for register, _ in saves):
            r8_saved = True
        if any(
            STORE_RE.match(instruction) and re.search(r"\[r8(?:[+-]\d+)?\]", instruction)
            for instruction in body
        ):
            r8_store = True
    return 8 if r8_store and not r8_saved else 7


def analyse_body(body: list[str], scratch: int) -> dict:
    """Count allocator signals in one function's instruction strings.

    saves/restores  prologue stores of callee-saved homes and the matching
                    frame reloads at exit paths (a register may be restored
                    more than once; each return path pays its own reload).
    home_refs       mentions of the saved home registers outside the save and
                    restore instructions: how many uses the saved pair serves.
                    The address scratch register is never a home and is
                    excluded (in old output an EH function saves R8 even
                    though R8 is scratch).
    frame_*         memory operations whose base is R13 (the frame).
    direct_stores   integer/float stores whose base is an allocatable home
                    register other than the address scratch: the folded
                    [home+offset] form.
    indirect_stores stores through the address scratch or any other base: the
                    explicit-address fallback.
    threaded_*      reg-reg binary ALU results written straight into an
                    allocatable home (not the scratch) or into R6, the fallback.
    eh              a function with a landing pad. The backend saves the whole
                    callee-saved set (R8/R9/R10/R12) in such a function even
                    when it allocates none of them, so its saves/restores and
                    four saved frame words are an EH floor, not an allocator
                    cost. Marker: the emitted unwind/terminate calls.
    """
    saves, save_indices, eh = prologue(body)
    save_pairs = set(saves)

    restores = 0
    restore_indices: set[int] = set()
    frame_stores = frame_loads = 0
    direct_stores = indirect_stores = 0
    threaded = alu_fallbacks = 0
    home_refs = 0
    saved_registers = {register for register, _ in saves if register != scratch}
    for index, instruction in enumerate(body):
        if index not in save_indices:
            restore = RESTORE_RE.match(instruction)
            if restore is not None and (int(restore.group(1)), int(restore.group(2))) in save_pairs:
                restores += 1
                restore_indices.add(index)
        if index not in save_indices and index not in restore_indices:
            home_refs += sum(
                1 for match in REGISTER_RE.finditer(instruction) if int(match.group(1)) in saved_registers
            )
        if STORE_RE.match(instruction):
            base = MEMORY_RE.search(instruction)
            if base is not None:
                register = int(base.group(1))
                if register == 13:
                    frame_stores += 1
                elif register != scratch and register in ALLOCATABLE_HOMES:
                    direct_stores += 1
                else:
                    indirect_stores += 1
        elif LOAD_RE.match(instruction):
            base = MEMORY_RE.search(instruction)
            if base is not None and int(base.group(1)) == 13:
                frame_loads += 1
        binary = BINARY_RE.match(instruction)
        if binary is not None:
            destination = int(binary.group(2))
            if destination != scratch and destination in ALLOCATABLE_HOMES:
                threaded += 1
            elif destination == 6:
                alu_fallbacks += 1
    return {
        "saves": len(saves),
        "restores": restores,
        "home_refs": home_refs,
        "frame_stores": frame_stores,
        "frame_loads": frame_loads,
        "direct_stores": direct_stores,
        "indirect_stores": indirect_stores,
        "threaded_results": threaded,
        "alu_fallbacks": alu_fallbacks,
        "eh": eh,
    }


def parse_assembly(text: str) -> tuple[int, list[dict]]:
    """Read every emitted function: frame, enter, instruction body."""
    lines = text.splitlines()
    total_instructions = count_instructions(text)
    functions: list[dict] = []
    index = 0
    while index < len(lines):
        line = stripped(lines[index])
        if not line.startswith(".debug_function "):
            index += 1
            continue
        fields = line[len(".debug_function ") :].rsplit(" ", 3)
        if len(fields) != 4:
            raise ToolError(f"malformed .debug_function line: {lines[index].strip()}")
        display, symbol, frame_text, _return_type = fields
        frame = int(frame_text)
        cursor = index + 1
        while cursor < len(lines) and not is_instruction(stripped(lines[cursor])):
            cursor += 1
        if cursor >= len(lines):
            raise ToolError(f"function {symbol}: .debug_function without an enter")
        enter = ENTER_RE.match(stripped(lines[cursor]))
        if enter is None:
            raise ToolError(
                f"function {symbol}: expected enter after .debug_function, got {lines[cursor].strip()!r}"
            )
        enter_frame = int(enter.group(1))
        end_marker = f".L{symbol}.end:"
        body: list[str] = []
        cursor += 1
        while cursor < len(lines):
            instruction = stripped(lines[cursor])
            if instruction == end_marker:
                break
            if is_instruction(instruction):
                body.append(instruction)
            cursor += 1
        else:
            raise ToolError(f"function {symbol}: no {end_marker} label in the assembly")
        functions.append(
            {
                "display": display,
                "symbol": symbol,
                "frame": frame,
                "enter_frame": enter_frame,
                # len(body) counts the instructions after ENTER; the function's
                # instruction count includes ENTER itself (ENTER .. LEAVE/RET).
                "instructions": len(body) + 1,
                "body": body,
            }
        )
        index = cursor + 1
    return total_instructions, functions


def parse_kro(path: Path) -> tuple[int, dict[str, int]]:
    """Return the .text byte total and per-function byte sizes from a KRO object."""
    data = path.read_bytes()
    if len(data) < 120 or data[:4] != b"KRO\0":
        raise ToolError(f"{path} is not a KRO object")
    section_count = struct.unpack_from("<I", data, 24)[0]
    symbol_count = struct.unpack_from("<I", data, 28)[0]
    string_offset = struct.unpack_from("<Q", data, 36)[0]
    string_size = struct.unpack_from("<Q", data, 44)[0]
    if 120 + section_count * 64 > len(data) or string_offset + string_size > len(data):
        raise ToolError(f"{path} has tables past the file end")
    string_table = data[string_offset : string_offset + string_size]

    def symbol_name(offset: int) -> str:
        end = string_table.find(b"\0", offset)
        if end < 0:
            return string_table[offset:].decode("utf-8", "replace")
        return string_table[offset:end].decode("utf-8", "replace")

    text_bytes = 0
    for section in range(section_count):
        record = 120 + section * 64
        section_type = struct.unpack_from("<H", data, record + 4)[0]
        if section_type == 1:
            text_bytes += struct.unpack_from("<Q", data, record + 24)[0]

    begins: dict[str, int] = {}
    ends: dict[str, int] = {}
    base = 120 + section_count * 64
    for index in range(symbol_count):
        record = base + index * 40
        name = symbol_name(struct.unpack_from("<I", data, record)[0])
        value = struct.unpack_from("<Q", data, record + 16)[0]
        if name.startswith(".L") and name.endswith(".begin"):
            begins[name[2:-6]] = value
        elif name.startswith(".L") and name.endswith(".end"):
            ends[name[2:-4]] = value
    function_bytes = {
        stem: ends[stem] - value for stem, value in begins.items() if stem in ends
    }
    return text_bytes, function_bytes


def parse_dump_stats(text: str) -> tuple[dict[str, dict[str, int]], dict[str, int]]:
    rows: dict[str, dict[str, int]] = {}
    total = {"instructions": 0, "blocks": 0, "frame": 0}
    for line in text.splitlines():
        if not line.startswith("stats\t"):
            continue
        fields = line.split("\t")
        if len(fields) != 5:
            continue
        name, instructions, blocks, frame = fields[1], int(fields[2]), int(fields[3]), int(fields[4])
        entry = {"ir_instructions": instructions, "ir_blocks": blocks, "frame": frame}
        if name == "TOTAL":
            total = entry
        else:
            rows[name] = entry
    return rows, total


# ---------------------------------------------------------------------------
# measurement
# ---------------------------------------------------------------------------


def unit_measurement(m: Measurement, group: dict, unit: dict, opt: str) -> dict:
    """Compile one static unit, cross-check its artefacts and return its rows."""
    row = unit["row"]
    source = unit["source"]
    assembly_path, object_path, stats_path = m.compile_static(row, source, opt)
    assembly_text = assembly_path.read_text(encoding="utf-8", errors="replace")
    total_instructions, functions = parse_assembly(assembly_text)
    text_bytes, function_bytes = parse_kro(object_path)
    dump_rows, dump_total = parse_dump_stats(
        stats_path.read_text(encoding="utf-8", errors="replace")
    )

    scratch = choose_scratch(functions)
    scratch_name = f"r{scratch}"
    by_symbol = {function["symbol"]: function for function in functions}
    row_ids = {spec["symbol"]: spec["row"] for spec in unit["functions"]}
    function_rows: list[dict] = []
    frame_sum = 0
    instruction_sum = 0
    byte_sum = 0
    signals = {
        "saves": 0,
        "restores": 0,
        "home_refs": 0,
        "frame_stores": 0,
        "frame_loads": 0,
        "direct_stores": 0,
        "indirect_stores": 0,
        "threaded_results": 0,
        "alu_fallbacks": 0,
        "eh": 0,
    }
    for function in functions:
        symbol = function["symbol"]
        function_name = row_ids.get(symbol, f"{row}.{symbol}")
        function.update(analyse_body(function["body"], scratch))
        if function["frame"] != function["enter_frame"]:
            m.fail(
                function_name,
                f"frame oracle: .debug_function says {function['frame']} bytes, "
                f"enter allocates {function['enter_frame']}",
            )
        if symbol not in function_bytes:
            m.fail(function_name, "no .L<symbol>.begin/.end labels in the KRO object")
        size = function_bytes.get(symbol, 0)
        dump = dump_rows.get(symbol)
        if dump is None:
            m.fail(function_name, "function is missing from --dump-stats")
        elif dump["frame"] != function["frame"]:
            m.fail(
                function_name,
                f"frame oracle: --dump-stats says {dump['frame']} bytes, "
                f"emitted .debug_function says {function['frame']}",
            )
        frame_sum += function["frame"]
        instruction_sum += function["instructions"]
        byte_sum += size
        for key in signals:
            signals[key] += function[key]
        function_rows.append(
            {
                "opt": opt,
                "group": group["name"],
                "row": function_name,
                "unit": row,
                "source": source,
                "symbol": symbol,
                "display": function["display"],
                "instructions": function["instructions"],
                "text_bytes": size,
                "frame_bytes": function["frame"],
                "frame_words": function["frame"] // 4,
                "ir_instructions": dump["ir_instructions"] if dump else "",
                "ir_blocks": dump["ir_blocks"] if dump else "",
                "scratch": scratch_name,
                "frame_check": "ok" if function["frame"] == function["enter_frame"] and (dump is not None and dump["frame"] == function["frame"]) else "fail",
                **{key: function[key] for key in signals},
            }
        )

    if instruction_sum != total_instructions:
        m.fail(
            row,
            f"{total_instructions - instruction_sum} instruction line(s) sit outside emitted functions",
        )
    if byte_sum != text_bytes:
        m.fail(row, f"function bytes sum to {byte_sum}, KRO .text is {text_bytes}")
    dump_frames = sum(entry["frame"] for name, entry in dump_rows.items() if name in by_symbol)
    if dump_total["frame"] != frame_sum:
        m.fail(
            row,
            f"frame oracle: --dump-stats TOTAL frame is {dump_total['frame']}, "
            f"emitted frames sum to {frame_sum}",
        )
    if dump_frames != frame_sum:
        m.fail(row, f"--dump-stats per-function frames sum to {dump_frames}, emitted frames to {frame_sum}")
    extra = [
        name
        for name, entry in dump_rows.items()
        if entry["ir_instructions"] > 0 and name not in by_symbol
    ]
    if extra:
        m.fail(row, "functions with IR but no emitted body: " + ", ".join(sorted(extra)[:8]))

    file_row = {
        "opt": opt,
        "group": group["name"],
        "row": row,
        "kind": "file",
        "unit": row,
        "source": source,
        "symbol": "",
        "display": "",
        "instructions": total_instructions,
        "text_bytes": text_bytes,
        "asm_bytes": assembly_path.stat().st_size,
        "frame_bytes": frame_sum,
        "frame_words": frame_sum // 4,
        **{key: value for key, value in signals.items() if key != "eh"},
        "eh_functions": signals["eh"],
        "scratch": scratch_name,
        "function_rows": function_rows,
    }
    return file_row


def row_for_summary(file_row: dict, function: dict | None = None) -> dict:
    """Project a file row or one of its functions onto the summary schema."""
    if function is not None:
        return {
            "opt": file_row["opt"],
            "group": file_row["group"],
            "row": function["row"],
            "kind": "function",
            "unit": file_row["row"],
            "source": file_row["source"],
            "symbol": function["symbol"],
            "display": function["display"],
            "instructions": function["instructions"],
            "text_bytes": function["text_bytes"],
            "asm_bytes": "",
            "frame_bytes": function["frame_bytes"],
            "frame_words": function["frame_words"],
            "saves": function["saves"],
            "restores": function["restores"],
            "home_refs": function["home_refs"],
            "frame_stores": function["frame_stores"],
            "frame_loads": function["frame_loads"],
            "direct_stores": function["direct_stores"],
            "indirect_stores": function["indirect_stores"],
            "threaded_results": function["threaded_results"],
            "alu_fallbacks": function["alu_fallbacks"],
            "eh_functions": function["eh"],
            "scratch": file_row["scratch"],
        }
    keys = (
        "instructions",
        "text_bytes",
        "asm_bytes",
        "frame_bytes",
        "frame_words",
        "saves",
        "restores",
        "home_refs",
        "frame_stores",
        "frame_loads",
        "direct_stores",
        "indirect_stores",
        "threaded_results",
        "alu_fallbacks",
        "eh_functions",
    )
    cloned = {key: file_row[key] for key in keys}
    return {
        "opt": file_row["opt"],
        "group": file_row["group"],
        "row": file_row["row"],
        "kind": "file",
        "unit": file_row["row"],
        "source": file_row["source"],
        "symbol": "",
        "display": "",
        "scratch": file_row["scratch"],
        **cloned,
    }


def total_row(group: dict, file_rows: list[dict]) -> dict:
    keys = (
        "instructions",
        "text_bytes",
        "asm_bytes",
        "frame_bytes",
        "frame_words",
        "saves",
        "restores",
        "home_refs",
        "frame_stores",
        "frame_loads",
        "direct_stores",
        "indirect_stores",
        "threaded_results",
        "alu_fallbacks",
        "eh_functions",
    )
    summed = {key: sum(row[key] for row in file_rows) for key in keys}
    return {
        "opt": file_rows[0]["opt"],
        "group": group["name"],
        "row": group["total"]["row"],
        "kind": "group",
        "unit": "",
        "source": f"{len(file_rows)} units",
        "symbol": "",
        "display": "",
        **summed,
        "scratch": "/".join(sorted({row["scratch"] for row in file_rows})),
    }


# ---------------------------------------------------------------------------
# tabular output
# ---------------------------------------------------------------------------

SUMMARY_KEYS = (
    "opt",
    "group",
    "row",
    "kind",
    "unit",
    "source",
    "symbol",
    "display",
    "scratch",
    "instructions",
    "text_bytes",
    "asm_bytes",
    "frame_bytes",
    "frame_words",
    "saves",
    "restores",
    "home_refs",
    "frame_stores",
    "frame_loads",
    "direct_stores",
    "indirect_stores",
    "threaded_results",
    "alu_fallbacks",
    "eh_functions",
    "vm_steps",
    "vm_status",
    "expected_status",
    "vm_check",
    "check",
)
DELTA_KEYS = (
    "d_instr",
    "d_text",
    "d_frame",
    "d_steps",
    "d_saves",
    "d_restores",
    "d_home_refs",
    "d_direct",
    "d_threaded",
)
FUNCTION_KEYS = (
    "opt",
    "group",
    "row",
    "unit",
    "source",
    "symbol",
    "display",
    "scratch",
    "instructions",
    "text_bytes",
    "frame_bytes",
    "frame_words",
    "ir_instructions",
    "ir_blocks",
    "saves",
    "restores",
    "home_refs",
    "frame_stores",
    "frame_loads",
    "direct_stores",
    "indirect_stores",
    "threaded_results",
    "alu_fallbacks",
    "eh",
    "frame_check",
)


def write_tsv(path: Path, keys: tuple[str, ...], rows: list[dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as output:
        output.write("\t".join(keys) + "\n")
        for row in rows:
            output.write("\t".join(str(row.get(key, "")) for key in keys) + "\n")


def read_tsv(path: Path) -> dict[tuple[str, ...], dict]:
    result: dict[tuple[str, ...], dict] = {}
    lines = path.read_text(encoding="utf-8").splitlines()
    if not lines:
        return result
    header = lines[0].split("\t")
    for raw in lines[1:]:
        if not raw.strip():
            continue
        fields = raw.split("\t")
        row = {header[i]: (fields[i] if i < len(fields) else "") for i in range(len(header))}
        result[(row["opt"], row["group"], row["row"], row.get("kind", "function"))] = row
    return result


def integer(value: object) -> int | None:
    try:
        return int(str(value))
    except (TypeError, ValueError):
        return None


def delta(current: object, baseline: object) -> str:
    left = integer(current)
    right = integer(baseline)
    if left is None or right is None:
        return ""
    difference = left - right
    return f"{difference:+d}" if difference else "0"


def attach_deltas(rows: list[dict], baseline: dict, by_function: bool = False) -> int:
    changed = 0
    for row in rows:
        key = (row["opt"], row["group"], row["row"], "function" if by_function else row["kind"])
        previous = baseline.get(key)
        if previous is None:
            for name in DELTA_KEYS:
                row[name] = ""
            continue
        if by_function:
            row["d_instr"] = delta(row.get("instructions"), previous.get("instructions"))
            row["d_text"] = delta(row.get("text_bytes"), previous.get("text_bytes"))
            row["d_frame"] = delta(row.get("frame_bytes"), previous.get("frame_bytes"))
            row["d_steps"] = ""
            row["d_saves"] = delta(row.get("saves"), previous.get("saves"))
            row["d_restores"] = delta(row.get("restores"), previous.get("restores"))
            row["d_home_refs"] = delta(row.get("home_refs"), previous.get("home_refs"))
            row["d_direct"] = delta(row.get("direct_stores"), previous.get("direct_stores"))
            row["d_threaded"] = delta(row.get("threaded_results"), previous.get("threaded_results"))
        else:
            row["d_instr"] = delta(row.get("instructions"), previous.get("instructions"))
            row["d_text"] = delta(row.get("text_bytes"), previous.get("text_bytes"))
            row["d_frame"] = delta(row.get("frame_bytes"), previous.get("frame_bytes"))
            row["d_steps"] = delta(row.get("vm_steps"), previous.get("vm_steps"))
            row["d_saves"] = delta(row.get("saves"), previous.get("saves"))
            row["d_restores"] = delta(row.get("restores"), previous.get("restores"))
            row["d_home_refs"] = delta(row.get("home_refs"), previous.get("home_refs"))
            row["d_direct"] = delta(row.get("direct_stores"), previous.get("direct_stores"))
            row["d_threaded"] = delta(row.get("threaded_results"), previous.get("threaded_results"))
        deltas = (
            row.get("d_instr"),
            row.get("d_text"),
            row.get("d_frame"),
            row.get("d_steps"),
            row.get("d_saves"),
            row.get("d_restores"),
            row.get("d_home_refs"),
            row.get("d_direct"),
            row.get("d_threaded"),
        )
        if any(value not in ("", "0") for value in deltas):
            changed += 1
    return changed


def render(headers: list[str], rows: list[list[str]], right: set[int]) -> str:
    widths = [len(header) for header in headers]
    for row in rows:
        for index, cell in enumerate(row):
            widths[index] = max(widths[index], len(cell))
    lines = ["  ".join(header.rjust(widths[i]) if i in right else header.ljust(widths[i]) for i, header in enumerate(headers)).rstrip()]
    for row in rows:
        lines.append(
            "  ".join(cell.rjust(widths[i]) if i in right else cell.ljust(widths[i]) for i, cell in enumerate(row)).rstrip()
        )
    return "\n".join(lines)


def print_tables(rows: list[dict], options: argparse.Namespace, compare: bool) -> None:
    primary = [row for row in rows if row.get("_show")]
    headline = (
        "Core metrics (instructions and bytes are static; vm_steps is the retired-instruction "
        "count of the image)"
    )
    print(headline)
    headers = ["opt", "row", "instr", "text_B", "asm_B", "frame_B", "vm_steps"]
    keys = ["instructions", "text_bytes", "asm_bytes", "frame_bytes", "vm_steps"]
    if compare:
        headers += ["d_instr", "d_text", "d_frame", "d_steps"]
        keys += ["d_instr", "d_text", "d_frame", "d_steps"]
    table = []
    for row in primary:
        cells = [row["opt"], row["row"]] + [str(row.get(key, "")) for key in keys]
        table.append(cells)
    print(render(headers, table, right=set(range(2, len(headers)))))
    print()
    print("Allocator signals (counted in the emitted assembly; file rows sum their functions)")
    headers = [
        "opt",
        "row",
        "saves",
        "restores",
        "eh_fn",
        "home_refs",
        "frame_st",
        "frame_ld",
        "direct_st",
        "ind_st",
        "threaded",
        "alu_fb",
    ]
    keys = [
        "saves",
        "restores",
        "eh_functions",
        "home_refs",
        "frame_stores",
        "frame_loads",
        "direct_stores",
        "indirect_stores",
        "threaded_results",
        "alu_fallbacks",
    ]
    if compare:
        headers += ["d_saves", "d_restores", "d_home_refs", "d_direct", "d_threaded"]
        keys += ["d_saves", "d_restores", "d_home_refs", "d_direct", "d_threaded"]
    table = []
    for row in primary:
        table.append([row["opt"], row["row"]] + [str(row.get(key, "")) for key in keys])
    print(render(headers, table, right=set(range(2, len(headers)))))


# ---------------------------------------------------------------------------
# entry point
# ---------------------------------------------------------------------------


def find_default(candidates: list[str], description: str) -> str:
    for candidate in candidates:
        path = REPO / candidate
        if path.is_file():
            return candidate
    raise ToolError(
        f"no {description} found; pass --krc/--vm or build the tree's default binaries "
        f"(looked for {', '.join(candidates)})"
    )


def validate_opt(value: str) -> str:
    text = value.strip()
    if text in ("O0", "O1", "O2", "Os"):
        return "-" + text
    if text in ("-O0", "-O1", "-O2", "-Os"):
        return text
    raise ToolError(f"unsupported optimisation level {value!r}; use -O0, -O1, -O2 or -Os")


def toolchain_text(m: Measurement, args: argparse.Namespace) -> str:
    lines = []
    lines.append(f"captured: {datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')}")
    lines.append(f"work: {m.rel(m.tag_dir)}")

    def describe(label: str, path_text: str) -> None:
        path = Path(path_text)
        if not path.is_absolute():
            path = REPO / path
        lines.append(f"{label}: {m.rel(path)}")
        if path.is_file():
            lines.append(f"{label}_sha256: {hashlib.sha256(path.read_bytes()).hexdigest()}")
            try:
                result = subprocess.run(
                    [str(path), "--version"],
                    cwd=REPO,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=20,
                )
                for version_line in result.stdout.strip().splitlines()[-2:]:
                    lines.append(f"{label}_version: {version_line.strip()}")
            except OSError:
                pass
        else:
            lines.append(f"{label}_missing: {path}")

    describe("krc", m.krc)
    if m.image_krc != m.krc:
        describe("image_krc", m.image_krc)
    describe("vm", m.vm)
    lines.append(f"sysroot: {m.rel(m.sysroot)}")
    lines.append(f"runtime_dir: {m.rel(m.runtime_dir)}")
    try:
        head = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True, text=True, check=False
        ).stdout.strip()
        lines.append(f"git_head: {head or 'unknown'}")
        status = subprocess.run(
            ["git", "status", "--porcelain"], cwd=REPO, capture_output=True, text=True, check=False
        ).stdout.strip().splitlines()
        lines.append(f"git_dirty_paths: {len(status)}")
    except OSError:
        lines.append("git_head: unknown")
    lines.append(f"python: {sys.version.split()[0]}")
    lines.append("corpus:")
    for group in CORPUS:
        if group["name"] in args.selected_groups:
            lines.append(f"  {group['name']}: {group['title']}")
            for unit in group["units"]:
                lines.append(f"    {unit['row']}: {unit['source']}")
    return "\n".join(lines) + "\n"


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Measure the kr232 register allocator on the fixed corpus.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--krc", help="compiler that compiles the measured units (default: bin/debug/krc.exe)")
    parser.add_argument(
        "--image-krc",
        help="compiler that builds runtime objects, crt0 and links images (default: --krc); "
        "pass the current tree's krc when --krc is a historical baseline",
    )
    parser.add_argument("--vm", help="kr232 VM executable (default: bin/debug/kr232.exe)")
    parser.add_argument("--sysroot", help="target sysroot (default: krc/sysroot)")
    parser.add_argument("--runtime-dir", help="kr232 runtime sources (default: krc/targets/kr232/runtime)")
    parser.add_argument("--work", default=DEFAULT_WORK, help=f"scratch root (default: {DEFAULT_WORK})")
    parser.add_argument("--tag", default="current", help="run directory under --work (default: current)")
    parser.add_argument(
        "--opts",
        default=",".join(CORPUS_OPTS),
        help="comma-separated optimisation levels (default: -O2,-O1; quote a leading dash as --opts=-O2,-O1)",
    )
    parser.add_argument(
        "--groups",
        help="comma-separated corpus groups (default: all); names are "
        + ", ".join(group["name"] for group in CORPUS),
    )
    parser.add_argument("--no-vm", action="store_true", help="static measurements only; build and run no images")
    parser.add_argument(
        "--compare-to",
        help="baseline summary.tsv to diff against (its sibling functions.tsv is diffed when present)",
    )
    parser.add_argument("--all-rows", action="store_true", help="print the StartrekNG units and insert clones too")
    options = parser.parse_args(argv)

    try:
        options.krc = options.krc or find_default(["bin/debug/krc.exe", "bin/debug/krc", "bin/krc.exe", "bin/krc"], "krc")
        options.vm = options.vm or find_default(["bin/debug/kr232.exe", "bin/debug/kr232", "bin/kr232.exe", "bin/kr232"], "kr232 VM")
        options.sysroot = options.sysroot or "krc/sysroot"
        options.runtime_dir = options.runtime_dir or "krc/targets/kr232/runtime"
        for label, path_text in (("krc", options.krc), ("image-krc", options.image_krc or options.krc), ("vm", options.vm)):
            path = Path(path_text)
            if not path.is_absolute():
                path = REPO / path
            if not path.is_file():
                raise ToolError(f"{label} not found at {path_text}")
        for label, path_text in (("sysroot", options.sysroot), ("runtime dir", options.runtime_dir)):
            path = Path(path_text)
            if not path.is_absolute():
                path = REPO / path
            if not path.is_dir():
                raise ToolError(f"{label} not found at {path_text}")
        options.image_krc = options.image_krc or options.krc
        opts = [validate_opt(value) for value in options.opts.split(",") if value.strip()]
        if not opts:
            raise ToolError("--opts selected no optimisation level")
        names = [group["name"] for group in CORPUS]
        selected = names if not options.groups else [name.strip() for name in options.groups.split(",") if name.strip()]
        unknown = [name for name in selected if name not in names]
        if unknown:
            raise ToolError(f"unknown group(s): {', '.join(unknown)}; known: {', '.join(names)}")
        options.selected_groups = selected
        work = Path(options.work)
        if not work.is_absolute():
            work = REPO / work
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", options.tag):
            raise ToolError(f"tag {options.tag!r} must be a single path name")
        tag_dir = work / options.tag
        if tag_dir.exists():
            # The tag directory is this run's own output: clear it so stale raw
            # files from an earlier configuration cannot be read as this run's.
            resolved = tag_dir.resolve()
            if resolved == work.resolve() or work.resolve() not in resolved.parents:
                raise ToolError(f"refusing to replace {tag_dir}: it is not under {work}")
            shutil.rmtree(tag_dir)
    except ToolError as error:
        print(f"measure-kr232-allocator: {error}", file=sys.stderr)
        return 2

    measurement = Measurement(options, work, options.tag, opts)
    groups = [group for group in CORPUS if group["name"] in selected]
    summary: list[dict] = []
    all_functions: list[dict] = []
    try:
        for opt in opts:
            for group in groups:
                file_rows: list[dict] = []
                for unit in group["units"]:
                    file_row = unit_measurement(measurement, group, unit, opt)
                    file_rows.append(file_row)
                    file_summary = row_for_summary(file_row, None)
                    file_summary["_primary"] = unit["primary"]
                    summary.append(file_summary)
                    # Selected functions become summary rows; every function goes
                    # to the full per-function table.
                    for spec in unit["functions"]:
                        match = next(
                            (entry for entry in file_row["function_rows"] if entry["symbol"] == spec["symbol"]),
                            None,
                        )
                        if match is None:
                            measurement.fail(
                                spec["row"],
                                f"function {spec['symbol']} was not emitted for {unit['source']} {opt}",
                            )
                            continue
                        match["row"] = spec["row"]
                        match["display"] = spec["display"]
                        selected_row = row_for_summary(file_row, match)
                        selected_row["_primary"] = spec.get("primary", False)
                        summary.append(selected_row)
                    all_functions.extend(file_row["function_rows"])

                if group["total"]:
                    aggregate = total_row(group, file_rows)
                    aggregate["_primary"] = group["total"].get("primary", True)
                    summary.append(aggregate)

                if not options.no_vm and group["image"] is not None:
                    image_result = measurement.run_image(group, group["units"], opt)
                    # The image belongs to the group total when there is one,
                    # otherwise to its single unit row.
                    if group["total"]:
                        target_row = next(row for row in summary if row["row"] == group["total"]["row"] and row["opt"] == opt)
                    else:
                        target_row = next(row for row in summary if row["row"] == group["image"]["rows"][0] and row["opt"] == opt and row["kind"] == "file")
                    target_row["vm_steps"] = image_result["steps"]
                    target_row["vm_status"] = image_result["status"]
                    target_row["expected_status"] = image_result["expected"]
                    target_row["vm_check"] = image_result["check"]
                    if image_result["check"] != "ok":
                        measurement.fail(
                            target_row["row"],
                            "; ".join(image_result["problems"]) or "vm check failed",
                        )

                for row in summary:
                    if row["opt"] != opt:
                        continue
                    row.setdefault("vm_steps", "")
                    row.setdefault("vm_status", "")
                    row.setdefault("expected_status", "")
                    row.setdefault("vm_check", "")
                    row.setdefault("_primary", False)
                    row.setdefault("check", "")
    except ToolError as error:
        print(f"measure-kr232-allocator: {error}", file=sys.stderr)
        return 2

    # Which rows the default table shows.
    for row in summary:
        row["_show"] = bool(row.get("_primary")) or options.all_rows
        if row.get("kind") == "group":
            row["_show"] = bool(row.get("_primary")) or options.all_rows

    # Attach check status after all measurements.
    failed_rows: dict[str, list[str]] = {}
    for row, message in measurement.failures:
        failed_rows.setdefault(row, []).append(message)
    for row in summary:
        own = row["row"]
        if row["kind"] == "function":
            # A function row is exactly its own row id; the base insert row
            # must not inherit a clone's failure through the row prefix.
            failed = own in failed_rows
        else:
            prefix = own + "."
            failed = own in failed_rows or any(key.startswith(prefix) for key in failed_rows)
        row["check"] = "fail" if failed else "ok"
    if any(row["check"] == "fail" for row in summary):
        for row in summary:
            if row["check"] == "fail":
                row["_show"] = True
    for row in all_functions:
        row["frame_check"] = row.get("frame_check", "ok")

    baseline = None
    baseline_functions = None
    if options.compare_to:
        baseline_path = Path(options.compare_to)
        if not baseline_path.is_absolute():
            baseline_path = REPO / baseline_path
        if not baseline_path.is_file():
            print(f"measure-kr232-allocator: baseline not found at {baseline_path}", file=sys.stderr)
            return 2
        baseline = read_tsv(baseline_path)
        sibling = baseline_path.with_name("functions.tsv")
        if sibling.is_file():
            baseline_functions = read_tsv(sibling)
        else:
            print(
                f"compare: no functions.tsv beside {baseline_path.name}; "
                "summary rows compare, per-function deltas are skipped",
                file=sys.stderr,
            )
        changed_summary = attach_deltas(summary, baseline)
        changed_functions = (
            attach_deltas(all_functions, baseline_functions, by_function=True) if baseline_functions else 0
        )
    else:
        changed_summary = changed_functions = 0

    summary_keys = SUMMARY_KEYS + (DELTA_KEYS if baseline is not None else ())
    function_keys = FUNCTION_KEYS + (DELTA_KEYS if baseline_functions is not None else ())
    # Summary rows do not carry the per-function helper collection.
    for row in summary:
        row.setdefault("asm_bytes", "")
        row.setdefault("vm_steps", "")
        row.setdefault("vm_status", "")
        row.setdefault("expected_status", "")
        row.setdefault("vm_check", "")
    write_tsv(measurement.tag_dir / "summary.tsv", summary_keys, summary)
    write_tsv(measurement.tag_dir / "functions.tsv", function_keys, all_functions)
    measurement.write_text(measurement.tag_dir / "commands.txt", "\n".join(measurement.commands) + "\n")
    measurement.write_text(measurement.tag_dir / "toolchain.txt", toolchain_text(measurement, options))

    print_tables(summary, options, compare=baseline is not None)
    print()
    print(f"wrote {measurement.rel(measurement.tag_dir / 'summary.tsv')}")
    print(f"wrote {measurement.rel(measurement.tag_dir / 'functions.tsv')}")
    print(f"wrote {measurement.rel(measurement.tag_dir / 'commands.txt')}")
    print(f"wrote {measurement.rel(measurement.tag_dir / 'toolchain.txt')}")
    if baseline is not None:
        current_keys = {(row["opt"], row["group"], row["row"], row["kind"]) for row in summary}
        missing = [key for key in baseline if key not in current_keys]
        print(
            f"compare: {changed_summary} summary row(s) and {changed_functions} function row(s) differ; "
            f"{len(missing)} baseline summary row(s) are not in this run"
        )
    for row, message in measurement.failures:
        print(f"CHECK FAILED [{row}]: {message}", file=sys.stderr)
    if measurement.failures:
        print(
            f"measure-kr232-allocator: {len(measurement.failures)} check(s) failed; raw outputs kept in "
            f"{measurement.rel(measurement.tag_dir)}",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
