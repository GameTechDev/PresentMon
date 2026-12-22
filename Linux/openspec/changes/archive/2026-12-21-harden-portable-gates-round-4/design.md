# Design

## Context

Follow-up to `harden-portable-gates-round-3` after a fourth review pass; see proposal.md for motivation. The change is
confined to the sysroot self-containment check and its tests.

## Goals / Non-Goals

**Goals:**
- Treat pkg-config flag fields with the same containment rule as pkg-config variables.

**Non-Goals:**
- Following `Requires:` chains between `.pc` files.
- Rewriting absolute flag paths during sysroot normalization; an absolute host path in a flag is reported, not fixed.

## Decisions

**Flag fields are tokenised with `shlex` and expanded per token.** `${var}` and `${pcfiledir}` are substituted from the
file's own definitions after splitting, so a quoted path that contains a variable stays one operand.

**Path operands come from a fixed flag list.** `-I`, `-L`, `-F`, `-isystem`, `-iquote`, `-idirafter`, `-isysroot`,
`-iwithsysroot` and `-include`, attached or as the next token, plus any bare absolute token. Longer flag names are
matched first so `-isystem` is not read as a shorter flag.

**An operand is a violation when its expanded real path is outside the real sysroot.** Operands that still hold an
unresolved reference, or that are relative, are not judged, matching the variable rule.

## Risks / Trade-offs

- [The flag list can miss an unusual path-taking flag] -> Ubuntu `.pc` files use `-I` and `-L`; the real sysroot
  passes, and the list is one constant to extend.
