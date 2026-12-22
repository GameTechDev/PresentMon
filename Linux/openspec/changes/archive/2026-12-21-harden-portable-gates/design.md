# Design

## Context

The gates and the manifest regeneration tool were introduced by `add-portable-glibc-build`. This change closes
verification gaps found in review; see proposal.md for motivation. The regeneration tool is maintainer-only, and
consumers verify packages against the committed manifest, so the manifest is the root of trust for portable builds.

## Goals / Non-Goals

**Goals:**
- Gates fail on inputs they previously passed silently.
- The manifest cannot be generated from unauthenticated indexes.
- A missing package fails acquisition in seconds, not minutes.

**Non-Goals:**
- Support for spaces in the sysroot cache path or compiler directory (the portable configure fails loudly there).
- Full JSON grammar validation in the installer preflight; `BUILD_INFO.json` is a damage check, not a trust boundary.

## Decisions

**Pinned signing keys are vendored in the repository.** The Ubuntu archive key and the ubuntu-toolchain-r/test PPA key
are stored as armored public keys under `scripts/portable/keys/` and referenced with apt `signed-by=`. Fingerprints
are recorded in the regeneration script. Alternatives: the host keyring (not pinned, absent on non-Ubuntu hosts) and
keeping `trusted=yes` (no authentication). The script also scans the `apt-get update` log for signature errors, so a
rejected index fails regeneration whatever apt's exit status was.

**Symlinks are resolved before containment checks.** Allowed roots were already resolved; candidate paths now are too,
so a link inside the source or build tree to a host directory is judged by its target.

**Library and object operands are checked by suffix.** A static host archive leaves no `DT_NEEDED` entry for the ELF
gate, so absolute operands ending in `.a`, `.so[.N]`, `.o` or `.obj` are checked against the allowed roots with the
flag values. Other operand kinds are not covered.

**Exclusions are applied by the closure computation.** Excluded packages stay in the resolved set so that a dependency
clause whose first alternative is excluded is cut, rather than falling through to a later alternative that happens to
be present.

**Permanent client errors fail on the first request.** Client errors other than 408 and 429 are not retried; those two
and all server errors keep the bounded backoff.

## Risks / Trade-offs

- [The PPA signing key rotates] -> Regeneration fails closed until the pinned key is replaced; the PPA's index is also
  signed by an older key that is deliberately not pinned.
- [Suffix-based operand check misses unusual library names] -> The ELF gate still catches dynamic dependencies; the
  check targets the static-archive case.
