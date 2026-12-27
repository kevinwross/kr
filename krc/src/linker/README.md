# Linker

`kro_object.*` holds the object model. The linker reads KRO objects and archives, resolves symbols (including weak definitions), applies relocations, builds KDBG data from the debug bridge, and writes the per-target images: the KR32 writer is in `linker.cpp`, and the KR216/KR232 writers are `kr216_image.*` and `kr232_image.*`; `archive.*` reads GNU and BSD KRO archives. COMDAT groups are not implemented. KR16 and its `kr16_image.*` writer were removed by [ADR 0076](../../docs/decisions/0076-remove-kr16-target.md).

Design: [docs/object.md](../../docs/object.md), `plan.md` §12.
