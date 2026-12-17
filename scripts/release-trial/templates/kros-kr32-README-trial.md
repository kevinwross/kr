# KR32OS in the trial tree

Sources were staged from `vm/kr32/kr32os`; `images/` holds the images built by
the staged `build.ps1`.

Trial-only build-script changes:

- repository root is `..\..` (the `kr/` root), not three levels up;
- the kernel ABI headers come from `runtime/kr32/include` (staged from
  `vm/kr32/include/kr32`);
- output goes to `images/` via `-Out <trial root>\kros\kr32\images`.

The resulting `kernel.kr32` records 12 sources under `kros/kr32/...`; all exist
under the release root. `bios.kr32` was built but has no `.kdbg` section, so BIOS
source-level debugging is not available from the current image. The debugger's
OS loader is retired; see `../README.md`.
