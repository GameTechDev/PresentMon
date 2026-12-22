# Spec Delta

## Purpose

Defines what continuous integration builds and checks for the Linux product so that every push and pull request is
verified with the same portable configuration that releases ship.

## ADDED Requirements

### Requirement: CI builds the portable preset
The Linux CI job SHALL configure and build the portable release preset instead of the host-native release preset, so
that CI exercises the configuration that releases ship.

#### Scenario: Push to the Linux branch
- **WHEN** a push or pull request touching the Linux product triggers the Linux CI workflow
- **THEN** the job configures and builds the portable release preset

### Requirement: CI uses clang 21
The Linux CI job SHALL compile with clang 21 so that its compiler matches the development toolchain and accepts the
GCC 15.2 libstdc++ headers supplied by the sysroot.

#### Scenario: Compiler version in CI
- **WHEN** the CI configure step runs
- **THEN** CMake reports a Clang 21 C++ compiler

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
