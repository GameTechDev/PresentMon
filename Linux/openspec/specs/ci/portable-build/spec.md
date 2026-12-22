# portable-build Specification

## Purpose

Defines what continuous integration builds and checks for the Linux product so that every push and pull request is
verified with the same portable configuration that releases ship.

## Requirements

### Requirement: CI builds the portable preset
The Linux CI workflow SHALL configure and build the portable release preset, so that CI exercises the configuration
that releases ship. In a separate job it SHALL also configure and build the host-native release preset against the
runner's own development packages, so that code paths taken only with newer host headers keep compiling.

#### Scenario: Push to the Linux branch
- **WHEN** a push or pull request touching the Linux product triggers the Linux CI workflow
- **THEN** one job configures and builds the portable release preset and another configures and builds the host-native
  release preset

#### Scenario: Host-only code path breaks
- **WHEN** a change breaks compilation only against the runner's newer host headers (for example a branch guarded by a
  protocol version macro that the sysroot's headers do not define)
- **THEN** the host-native job fails

### Requirement: CI uses clang 21
The Linux CI job SHALL compile with clang 21 so that its compiler matches the development toolchain and accepts the
GCC 15.2 libstdc++ headers supplied by the sysroot. The compiler and linker SHALL be installed from the LLVM apt
repository using a signing key committed in the repository and checked against a pinned fingerprint, and CI SHALL NOT
download and execute an installer script.

#### Scenario: Compiler version in CI
- **WHEN** the CI configure step runs
- **THEN** CMake reports a Clang 21 C++ compiler

#### Scenario: Repository key does not match the pin
- **WHEN** the committed LLVM repository key is replaced by a key with another fingerprint, or by a file with more than
  one primary key
- **THEN** the toolchain install step fails before apt is configured to trust it

#### Scenario: No downloaded installer
- **WHEN** the CI workflow is read
- **THEN** it runs no script fetched from a remote host

### Requirement: CI runs the portable checks
The Linux CI job SHALL run the CI-tagged unit tests, the generated-shader and include-boundary checks, the glibc
compatibility gate, the old-glibc runtime test, and the host-leakage check against the portable build, and SHALL fail
when any of them fails.

#### Scenario: Compatibility regression
- **WHEN** a change causes a shipped binary to require a glibc symbol version above 2.35
- **THEN** the CI job fails at the compatibility gate

#### Scenario: Runtime regression on the baseline
- **WHEN** a change causes a portable test executable to fail to load under the glibc 2.35 runtime
- **THEN** the CI job fails at the old-glibc runtime test

### Requirement: CI caches the sysroot by sysroot key
The Linux CI job SHALL cache the acquired sysroot keyed by the same sysroot key the acquisition tool uses (manifest
contents and acquisition format version), so that an unchanged key does not re-download packages and any manifest or
format change invalidates the cache. The cache SHALL be saved once the sysroot has been acquired, even when a later
build or test step fails.

#### Scenario: Unchanged manifest
- **WHEN** CI runs twice with the same manifest and acquisition format version
- **THEN** the second run restores the sysroot from cache without downloading packages

#### Scenario: Changed manifest
- **WHEN** the manifest changes between CI runs
- **THEN** the cache misses and the sysroot is acquired from the snapshot archives

#### Scenario: Changed acquisition format
- **WHEN** the acquisition format version changes between CI runs with the same manifest
- **THEN** the cache misses and the sysroot is acquired again

#### Scenario: Failing run still saves the sysroot
- **WHEN** a CI run acquires the sysroot and then fails in a later build or test step
- **THEN** the next run with the same sysroot key restores the sysroot from cache

### Requirement: CI unit-tests the host-native build
The host-native CI job SHALL run the CI-tagged unit tests and the script tests of the host-native release build and
SHALL fail when any of them fails. It SHALL NOT acquire the sysroot or run the portable-only checks.

#### Scenario: Host-native unit test failure
- **WHEN** a CI-tagged unit test fails only in the host-native release build
- **THEN** the host-native CI job fails

#### Scenario: No sysroot in the host-native job
- **WHEN** the host-native CI job runs
- **THEN** it downloads no sysroot package and runs neither the compatibility gate, the old-glibc runtime test, nor
  the host-leakage check

### Requirement: CI script tests are discovered by pattern
The CI unit-test runner SHALL run every script test under `tests/` whose name ends in `_test.py`, without a hardcoded
list, and SHALL fail when it finds none.

#### Scenario: New script test
- **WHEN** a new `tests/<name>_test.py` is added
- **THEN** the next CI unit-test run executes it without any change to the runner

#### Scenario: No script tests found
- **WHEN** the runner finds no `tests/*_test.py`
- **THEN** it exits non-zero and names the missing tests
