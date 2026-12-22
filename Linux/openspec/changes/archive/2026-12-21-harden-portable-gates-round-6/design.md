# Design

## Context

Follow-up to `harden-portable-gates-round-5`. The change is confined to the sysroot self-containment check and its
test. The same review round also found that `ps` truncates long Xwayland command lines under an exported `COLUMNS`;
that is a one-flag fix in `scripts/graphical-session-env.sh`, outside any OpenSpec capability.

## Goals / Non-Goals

**Goals:**
- A check that inspected nothing must not report success.

**Non-Goals:**
- Changing how acquisition validates a freshly unpacked tree; it always passes a directory.

## Decisions

**The root test lives in `check()`.** Both the `check` command and acquisition call it, so every caller gets the
protection; a missing root returns a violation instead of raising, which keeps the command's output and exit code
uniform with the other violations.

## Risks / Trade-offs

- [None of note] -> The added test is a single `isdir` call before the scan.
