# Design

## Context

Follow-up to `harden-portable-gates-round-6` after an eighth review pass. Three findings: the patch comparison and the
CI installer are fixed here; the third (loader trace blind to libraries without initializers) was dismissed after a
test showed the loader logs every object, so only its stale documentation changes.

## Goals / Non-Goals

**Goals:**
- No GLIBC_ requirement above the baseline passes, whatever its number of components.
- The CI compiler install trusts only a key the repository itself carries.

**Non-Goals:**
- Pinning the apt package versions of clang and lld; the repository signature is the trust anchor, as it was with the
  script.
- Replacing the other CI actions (checkout, cache, upload) with digest-pinned versions.

## Decisions

**Versions compare as three-component tuples.** The baseline is padded with zeros, so `2.35` is `(2, 35, 0)`; this keeps
real two-component symbols and historical three-component ones such as `GLIBC_2.2.5` correct.

**The signing key is committed, not downloaded.** `scripts/ci/keys/apt-llvm-org.asc` follows the existing
`scripts/portable/keys/` pattern. The installer verifies that the file holds exactly one primary key with the pinned
fingerprint before apt trusts it through `signed-by`, so a damaged or swapped file fails the job. Alternative:
downloading the key at job time and checking the fingerprint; rejected because it adds a network trust step for no
gain.

**One script for both jobs.** `scripts/ci/install-llvm.sh` replaces the duplicated `llvm.sh` blocks, installs only
`clang-N` and `lld-N`, and has a `--check-key` mode so the verification can be tested without root or network.

## Risks / Trade-offs

- [LLVM rotates its signing key] -> The install fails closed with a fingerprint message; replacing the key file and
  fingerprint after review is the documented remedy.
- [The apt steps cannot be run in unit tests] -> The key check is tested; the install itself is exercised by the CI
  jobs, and the repository's signature was checked locally against the committed key.
