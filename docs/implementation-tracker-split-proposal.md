# Proposal — split the imported `krc/implementation.md` tracker

**Date:** 2026-12-27
**Owner:** `build-review-impl` (BUILD-02)
**Status:** acknowledged by the lead on 2026-12-27 as a lead-owned follow-up
for later; proposal only — `krc/implementation.md` is lead-owned and was not
edited in BUILD-02.
**Related:** DGX Medium "`implementation.md` is a 1.85 MB tracker with hundreds
of duplicated gate-log sections"; plan §6.6 BUILD-02.

## Measurements

| Measure | Value at `95862f4` |
|---|---|
| Size / lines | 1,853,348 bytes / 9,707 lines |
| `## Gate verification` sections | 16 |
| `### ... host gate (...)` timestamped records | 228 (224 Windows, 3 Linux ARM64, 1 first ARM64) |
| Cumulative gate-log block (`## Cross-host determinism (2026-11-29)` head, then historical records) | ~4,986 lines |
| `## 6. Running log` | ~2,877 lines |
| Status/milestones/checklists (`## 1`–`## 5`) | ~495 lines |

The "hundreds of duplicated gate-log sections" finding is accurate in substance:
228 timestamped host-gate records are embedded in one file. The current status
and evidence are buried; concurrent agents also edit the same file, making it a
merge-conflict hotspot. (The review's exact count and paths describe the
pre-merge tracker; the merged copy is what is measured here.)

## Proposed target structure

Keep `krc/implementation.md` as the **short current tracker** (rules,
definition of done, milestone table, open items, and a *latest gate* summary),
and move historical evidence to immutable per-batch records:

```text
krc/implementation.md                    # status + milestone table + current gate summary + running-log summary
krc/docs/gate-records/README.md           # index, format, how a gate record is added
krc/docs/gate-records/2026-12-27-<name>.md # one gate run per file (or one file per batch)
krc/docs/gate-records/history/...         # the 228 legacy host-gate + determinism blocks, moved verbatim
```

Rules for the split:

1. **Move, do not rewrite.** Preserve every timestamp, revision, configuration
   and count; add an index entry. The historical blocks are evidence, so a move
   commit should be verifiable by comparing extracted text/hashes.
2. `krc/implementation.md` keeps a small "latest gate" table and a link to the
   records index; the top status line stays the only place that claims current
   status.
3. New gate evidence goes to a new per-run file (or a single "current" file
   rotated at each milestone), not appended to the tracker. One writer per
   batch; the lead adds the index entry.
4. `docs/README.md` and `krc/README.md` point at the records index; the release
   archive does not need to ship the historical records (they are source-tree
   evidence).
5. Do not update `gaps.md`/review documents as part of the move.

## Suggested sequence (lead-owned)

1. Lead decides target layout and naming; a dedicated follow-up task (outside
   the active review streams) owns the move.
2. Capture the pre-move section inventory and a hash manifest of each moved
   block; move with a script that verifies the concatenation of moved text
   equals the removed text.
3. Trim the tracker to the current status page; update links in `krc/README.md`
   and `docs/README.md`.
4. Verify no broken links and re-run the docs check; commit as a documentation-
   only change.

## Why not now

The review streams are actively appending gate evidence and editing the file;
a 9.7k-line move during the review would conflict with them and obscure the
code diffs. The review's integration step should record new evidence in a
single section and leave the historical move to a separate task once the
streams settle. No tracker content was changed in BUILD-02.

## Record

The lead acknowledged this proposal on 2026-12-27 as a lead-owned follow-up to
be scheduled later. `krc/implementation.md` was not modified; the review
integration remains the only writer for the tracker during this batch.
