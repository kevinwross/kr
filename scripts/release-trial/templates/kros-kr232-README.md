# KR232 kernel (trial)

`kernel/kernel.s` is the minimal kernel currently used by the KR232 test suite,
seeded from `vm/kr232/targets/kr232/kernel/kernel.s`. It is a test kernel, not a
full KR232 OS, and there is no BIOS source yet.

- Built image: `images/kernel.kr232`.
- Debug: KDBG records `kros/kr232/kernel/kernel.s`; `kr232 dbg` resolves it live
  (verified through DAP from `C:\kr` and from another working directory).
- Full OS/BIOS: future work; add `bios/` and extend the kernel when available,
  keeping images under `images/`.
