# Design

## Context

Follow-up to `harden-portable-gates-round-4` after a fifth review pass; the change is confined to the ELF reader of
the glibc gate and its tests. The same review found a cache-directory recording bug in the toolchain, handled inside
`portable-build-review-fixes` because it is a flaw in that change's design.

## Goals / Non-Goals

**Goals:**
- An empty section list must never be the result of a dynamic ELF using a valid encoding.

**Non-Goals:**
- Interpreting `e_shstrndx` extension (`SHN_XINDEX`); the gate does not use section names.

## Decisions

**The extended count is read, not rejected.** Reading the count from section header 0 is a few lines and keeps valid
files checkable, so the gate neither fails nor skips them. A count of zero, or one that cannot fit in the file, is
rejected as unsupported so the gate still fails closed on a corrupt value.

## Risks / Trade-offs

- [Linkers that produce more than 65279 sections are not used for this product] -> The path exists for correctness,
  not for expected inputs; tests build the encoding synthetically.
