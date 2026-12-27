# Assembler

Each target supplies a syntax and encoding module over a shared framework: `kr32_assembler.*` and `kr32_encoder.*`, `kr216_encoder.*` and `kr216_object.*`, and `kr232_parser.*`, `kr232_assembler.*`, `kr232_encoder.*` and `kr232_object.*`. The shared `kro_writer.*` writes the KRO container.

KR16 and its assembler/encoder/object modules were removed by [ADR 0076](../../docs/decisions/0076-remove-kr16-target.md).

Design: `plan.md` §9.4, [docs/object.md](../../docs/object.md).
