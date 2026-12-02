# ARM64 testing (suspended)

ARM64 (Raspberry Pi) testing is suspended; see `krc/AGENTS.local.md` for the policy
and `debugger/docs/arm64-test-log.md` in the pre-merge repository for the last
verified revision.

The old instructions in this file described copying `krc_kr32`/`krc_kr16` binaries
into `vm/` for the compiler's executed rows. That no longer applies: the merged tree
builds all three VMs itself and the root wires the executed rows to the in-tree
`kr32`, `kr216` and `kr232` targets. An ARM64 run configures the same presets on
that host; there is no binary-copy or `build/vm/` fallback any more.
