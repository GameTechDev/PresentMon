## MODIFIED Requirements

### Requirement: Release packaging is blocked by gate failures
Release packaging SHALL run the compatibility gate and the old-glibc runtime test on the staged binaries before
creating the archive, and SHALL exit non-zero without producing a release archive when either fails or when the
sysroot the runtime test needs cannot be set up. Every binary in a release archive SHALL come from the build tree the
deploy built; release packaging SHALL offer no input that substitutes another binary.

#### Scenario: Gate failure during deploy
- **WHEN** the deploy script stages a binary that fails the compatibility gate
- **THEN** the deploy exits non-zero, reports the violation, and writes no release tarball and no deploy history entry

#### Scenario: Sysroot setup failure during deploy
- **WHEN** the sysroot needed by the old-glibc runtime test cannot be set up during a deploy
- **THEN** the deploy exits non-zero, reports the failure, removes its staging directory, and writes no release
  tarball and no deploy history entry

#### Scenario: No binary substitution
- **WHEN** a release is produced
- **THEN** each staged executable and shared object is the file the deploy's own build produced, whatever the calling
  environment contains

### Requirement: Release packaging builds only from a portable configuration
Release packaging SHALL configure its build tree with the test targets, the layer probe, and presentbench2 enabled,
whatever an earlier configuration of that tree cached, and SHALL accept a compiler selection for hosts where clang is
installed only under a versioned name. It SHALL verify, after configuring and before building, that its build tree is
configured as a portable build (portable option enabled, portable toolchain file selected, sysroot GCC installation
flag present), and SHALL exit non-zero without building or producing a release archive otherwise.

#### Scenario: Build tree lost its portable configuration
- **WHEN** the deploy's configure leaves the portable build tree without the portable option, the portable toolchain
  file, or the sysroot GCC installation flag (for example after CMake discarded a cache created with a different
  compiler)
- **THEN** the deploy exits non-zero before building, names the build tree, the missing setting, and the remedy, and
  writes no release tarball and no deploy history entry

#### Scenario: Test targets disabled in an earlier configuration
- **WHEN** the portable build tree was previously configured with the tests or presentbench2 disabled
- **THEN** the deploy's configure enables them, so the runtime test and the packaged presentbench2 come from the
  deploy's own build

#### Scenario: Versioned compiler
- **WHEN** the caller selects a versioned clang++ for the deploy
- **THEN** every deploy configure passes that compiler, so the portable cache is not discarded

## ADDED Requirements

### Requirement: Runtime test steps are bounded and diagnosable
Each process the old-glibc runtime test starts SHALL run in its own process group. When a step exceeds its time limit,
the test SHALL kill the whole group, bound the time spent collecting its remaining output, and report the step as
timed out. A failed or timed-out step SHALL report both its captured standard output and its standard error.

#### Scenario: Step leaves a child running
- **WHEN** a step times out while a child it started still holds the step's output pipes
- **THEN** the child is killed and the test reports the timeout without waiting on the child

#### Scenario: Failing unit test
- **WHEN** a unit test run under the old-glibc loader exits non-zero
- **THEN** the report includes the test runner's standard output, with its assertion details, as well as its standard
  error
