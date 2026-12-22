# Design

## Context

Follow-up to `harden-portable-gates` after a second review pass; see proposal.md for motivation. All changes are in
the release tooling, tests and docs; no product code changes.

## Goals / Non-Goals

**Goals:**
- Close the remaining ways host paths can enter a portable build unnoticed.
- Make the deploy, installer and runtime-test failures fail clearly instead of silently or by hanging.

**Non-Goals:**
- Support for spaces in the sysroot cache path or compiler directory (the portable configure fails loudly there).
- Full JSON grammar validation in the installer preflight; `BUILD_INFO.json` is a damage check, not a trust boundary.

## Decisions

**Linker forwarding is unwrapped by one helper.** `-Wl,a,b` and `-Xlinker X` are expanded into plain tokens before
flag and operand extraction, so forwarded arguments get exactly the checks direct ones get.

**Sysroot-relative includes are checked for containment first.** A `-iwithsysroot` value joined to the sysroot and
fully resolved must stay inside the sysroot; only then is the explicit-`usr/include` rule applied.

**Symlink containment uses `realpath` on both sides.** `normpath` collapses `..` across a directory link and accepts
a link that really leaves the sysroot; the real path of the link is compared with the real path of the root.

**Deploy forces the portable test targets on and takes the compiler from `PMON_DEPLOY_CXX`.** An environment variable
matches the script's other environment-driven inputs and keeps the compiler identical on every configure, which is what
stops CMake discarding the cache. Alternative: a `--cxx` option; rejected as a second way to say the same thing.

**Runtime-test steps run in their own session.** Killing the process group on timeout releases pipes held by
grandchildren; the final drain is bounded so a stray holder cannot hang the run past the timeout.

**Truncation is detected by length, not by exception.** `http.client` ends a short non-chunked body without an error,
so the received size is compared with `Content-Length` inside the retry loop; protocol errors such as an incomplete
read are caught with the other transient failures.

## Risks / Trade-offs

- [Unwrapping adds tokens such as `-Bstatic` from `-Wl,-Bstatic`] -> They resolve inside the build tree and pass; the
  check stays clean on the real portable build.
- [A stuck step's output may be lost when the drain times out] -> The timeout is still reported, which is the part
  that matters for the run.
