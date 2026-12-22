# Design

## Context

Follow-up to `harden-portable-gates-round-8`. The confinement check reads `calling init:` lines of an
`LD_DEBUG=files` trace. The loader prints that line for every object it loads, whether or not the object has
initializers; this was checked against the host loader and against the glibc 2.35 loader of the sysroot.

## Goals / Non-Goals

**Goals:**
- Keep a regression test for the loader behavior the check relies on.

**Non-Goals:**
- Parsing other loader records; the `calling init:` line is sufficient and already covers every loaded object.
- Running the test against the sysroot loader; the portable gate suite already runs the real runtime test with it.

## Decisions

**The test builds its fixture with the host C compiler and is skipped without one.** It uses `-nostartfiles` so the
library carries no `DT_INIT`, then `dlopen`s it from a small probe under `LD_DEBUG=files` and feeds the trace to the
check's own parser. If a future loader stopped logging such objects, the test would fail instead of the gap going
unnoticed.

## Risks / Trade-offs

- [Host loader differs from the 2.35 loader] -> The behavior was also checked once under the 2.35 loader; the test
  guards the parser contract on whatever loader the developer or CI runner has.
