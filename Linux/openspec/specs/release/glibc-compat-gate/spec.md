# glibc-compat-gate Specification

## Purpose

Guarantees that binaries meant to run on target machines actually load on the glibc baseline, by checking their ELF
dependencies against fixed rules and by executing them under the baseline glibc runtime, and blocks releases that fail.

## Requirements

### Requirement: Gate covers every target-facing ELF
The compatibility gate SHALL check every ELF file in the release package (presentmon, presentbench2, and the Vulkan
layer) and every test executable produced by the portable build. An ELF that has dynamic-linking sections (a dynamic
section or version-need section) but no dynamic symbol table SHALL be rejected as malformed rather than treated as a
static executable. A file that uses extended section numbering SHALL be read with its real section count, and an
extended count that is zero or larger than the file SHALL be rejected.

#### Scenario: New shipped binary
- **WHEN** a new executable or shared object is added to the release package
- **THEN** the gate checks it without a separate opt-in

#### Scenario: Dynamic ELF without a dynamic symbol table
- **WHEN** a checked ELF has a dynamic section or version-need section but no dynamic symbol table
- **THEN** the gate fails and reports the file as malformed

#### Scenario: Static ELF
- **WHEN** a checked ELF has no dynamic section, no version-need section and no dynamic symbol table
- **THEN** the gate treats it as static and passes it

#### Scenario: Extended section numbering
- **WHEN** a checked ELF stores its section count in section header 0 and its header count field is zero
- **THEN** the gate reads the real count and applies every dependency, version and export check to the file

#### Scenario: Invalid extended section count
- **WHEN** the header count field is zero and the count in section header 0 is zero or larger than the file
- **THEN** the gate reports the file as unsupported

### Requirement: glibc symbol version ceiling
No checked ELF SHALL require a GLIBC_ symbol version above the baseline, 2.35, nor a GLIBC_ version name that is not a
numeric release (for example `GLIBC_ABI_DT_RELR`, which a link using `-z pack-relative-relocs` requires and glibc 2.35
does not provide). Versions SHALL be compared with all their components, a missing patch component counting as 0.

#### Scenario: Symbol above the baseline
- **WHEN** a checked ELF imports a symbol whose required version is GLIBC_2.36 or later
- **THEN** the gate fails and reports the file, the symbol, and the version

#### Scenario: Symbols at or below the baseline
- **WHEN** every GLIBC_ version required by a checked ELF is 2.35 or older
- **THEN** the glibc ceiling check passes for that file

#### Scenario: Patch version above the baseline
- **WHEN** a checked ELF requires GLIBC_2.35.1
- **THEN** the gate fails and reports the file, the symbol, and the version

#### Scenario: Three-component version below the baseline
- **WHEN** a checked ELF requires GLIBC_2.2.5
- **THEN** the glibc ceiling check passes for that file

#### Scenario: Unrecognized version name
- **WHEN** a checked ELF requires a GLIBC_ version whose name is not a numeric release
- **THEN** the gate fails and reports the file, the symbol, and the version

### Requirement: No C++ runtime dependency
No checked ELF SHALL depend on libstdc++ or libgcc_s, or require any GLIBCXX_, CXXABI_, or GCC_ symbol version.

#### Scenario: Dynamic libstdc++ dependency
- **WHEN** a checked ELF lists libstdc++.so.6 as a needed library or requires a GLIBCXX_ version
- **THEN** the gate fails and reports the file and the dependency

### Requirement: Needed-library allowlist
Each checked ELF SHALL list only allowlisted shared libraries as needed. The Vulkan layer may need only glibc
components (libc, libm, ld-linux, and legacy split libraries) and the Vulkan loader. Executables may additionally need
wayland-client and xcb.

#### Scenario: Unexpected library
- **WHEN** a checked ELF lists a needed library outside the allowlist
- **THEN** the gate fails and names the file and the library

#### Scenario: Layer needs a windowing library
- **WHEN** the Vulkan layer lists wayland-client or xcb as a needed library
- **THEN** the gate fails and names the layer and the library, even though an executable may need the same library

#### Scenario: Executable needs libdecor
- **WHEN** an executable lists libdecor as a needed library
- **THEN** the gate fails and names the file and the library

### Requirement: Layer export surface
The Vulkan layer SHALL export only its Vulkan loader entry points; the gate SHALL fail if it exports any other symbol.
An exported symbol is any defined dynamic symbol with global, weak, or GNU-unique binding and default or protected
visibility. Every preset, host-native and portable, SHALL link the layer with the same export list the gate enforces.
The layer SHALL be identified by its own file name or by the name of the file a symbolic link to it resolves to, so
that a link which survives de-duplication cannot exempt it from the layer rules.

#### Scenario: Extra export
- **WHEN** the layer's dynamic symbol table contains a defined global symbol that is not a Vulkan layer entry point
- **THEN** the gate fails and names the symbol

#### Scenario: GNU-unique export
- **WHEN** the layer's dynamic symbol table contains a defined GNU-unique symbol, such as a C++ runtime template
  static
- **THEN** the gate fails and names the symbol

#### Scenario: Protected export
- **WHEN** the layer's dynamic symbol table contains a defined global symbol with protected visibility that is not a
  Vulkan layer entry point
- **THEN** the gate fails and names the symbol

#### Scenario: Host-native layer surface
- **WHEN** the layer built by a host-native release or debug preset is checked by the gate
- **THEN** the layer-surface rule passes: it exports exactly the entry points in the export list

#### Scenario: Symlink alias of the layer
- **WHEN** a directory holds the layer and a symbolic link to it whose name sorts before the layer's
- **THEN** the gate applies the layer's needed-library allowlist and export-surface rules to that file

### Requirement: Old-glibc runtime test
The portable build SHALL provide a test that runs, under the sysroot's own glibc 2.35 loader and libraries: the
CI-tagged unit tests, `presentmon --version`, and a load of the Vulkan layer that resolves its loader entry point. Any
load failure or test failure SHALL fail the test.

#### Scenario: Binaries run on glibc 2.35
- **WHEN** the old-glibc runtime test runs on the glibc 2.43 dev box
- **THEN** each executable is started by the glibc 2.35 loader with glibc 2.35 libraries and passes

### Requirement: Runtime test coverage fails closed
When the old-glibc runtime test is pointed at a build tree that lacks the unit test executable, it SHALL fail rather
than skip the unit tests. CI-tagged unit test cases that re-execute their own executable cannot run under an explicit
loader launch; they SHALL be excluded by tag, SHALL still run in the host-loader unit suite, and no other CI-tagged case
SHALL be excluded.

#### Scenario: Unit test executable missing
- **WHEN** the old-glibc runtime test is pointed at a build tree that has no unit test executable
- **THEN** the test fails and names the missing executable

#### Scenario: Self re-executing cases
- **WHEN** the old-glibc runtime test runs the CI-tagged unit tests
- **THEN** only the cases that re-execute their own executable are excluded, and those cases pass in the host-loader
  unit suite

#### Scenario: Layer requires a newer libm
- **WHEN** the layer requires a libm symbol version that glibc 2.35 does not provide
- **THEN** the layer load fails under the glibc 2.35 runtime and the test fails with the loader's error message

### Requirement: Runtime test is confined to the sysroot
The old-glibc runtime test SHALL verify that every shared object loaded by each started executable and by the layer
comes from the sysroot (the binaries under test and objects inside the build tree under test excepted), and SHALL
fail if any object is resolved from outside it, because the glibc loader falls back to host library directories for
any library the sysroot lacks. This SHALL hold for objects without initializers or constructors as well.

#### Scenario: Library resolved from the host
- **WHEN** an executable or the layer needs a shared library that the sysroot lacks and the host provides
- **THEN** the test fails and names the object and the host path it was loaded from, even if the process itself runs
  successfully

#### Scenario: Everything resolved from the sysroot
- **WHEN** every shared object loaded by the started executables and the layer is a file inside the sysroot
- **THEN** the confinement check passes

#### Scenario: Library without an initializer
- **WHEN** a shared object with no initializer, init array or constructor is loaded with `dlopen` from outside the
  sysroot
- **THEN** it appears in the loader trace the check reads and is reported like any other object

### Requirement: Static closure covers every shipped and test executable
The old-glibc runtime test SHALL verify the needed-library closure under the glibc 2.35 loader, inside the sysroot, for
presentmon, presentbench2, the layer, the layer probe, and the unit and isolated test executables, including those it
does not execute.

#### Scenario: presentbench2 closure
- **WHEN** the old-glibc runtime test runs on a portable build
- **THEN** presentbench2's needed-library closure under the glibc 2.35 loader resolves entirely inside the sysroot,
  without presentbench2 being executed

### Requirement: Gate runs in the portable test suite
The compatibility gate and the old-glibc runtime test SHALL be registered as tests of the portable preset, so that
running the portable test preset runs them. They SHALL NOT be registered in host-native presets.

#### Scenario: Portable test run
- **WHEN** the portable test preset is run
- **THEN** the compatibility gate and the old-glibc runtime test are among the executed tests

#### Scenario: Host-native test run
- **WHEN** a host-native test preset is run
- **THEN** neither the gate nor the old-glibc runtime test is executed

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

### Requirement: Release packaging uses the build tree's recorded sysroot
Release packaging SHALL run the old-glibc runtime test against the sysroot recorded in its build tree and SHALL NOT
acquire or select a sysroot on its own. It SHALL exit non-zero before building, without producing a release archive,
when the build tree records no sysroot cache directory.

#### Scenario: Recorded sysroot missing at test time
- **WHEN** the sysroot recorded in the deploy's build tree is not a valid cached sysroot when the runtime test needs it
- **THEN** the deploy exits non-zero, reports the sysroot setup failure, removes its staging directory, and writes no
  release tarball and no deploy history entry

#### Scenario: Deploy environment names another cache
- **WHEN** the deploy runs with the cache location override set to a directory other than the one the build tree
  recorded
- **THEN** the runtime test uses the sysroot under the recorded directory

#### Scenario: No recorded cache directory
- **WHEN** the deploy's configure leaves the build tree without a recorded sysroot cache directory
- **THEN** the deploy exits non-zero before building, names the build tree, the missing setting, and the remedy, and
  writes no release tarball and no deploy history entry
