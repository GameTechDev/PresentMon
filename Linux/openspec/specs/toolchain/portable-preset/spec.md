# portable-preset Specification

## Purpose

Defines the opt-in portable build configuration: compiling and linking the whole tree with the host clang and lld
against the baseline sysroot so that the outputs run on any distro at or above the glibc baseline, while the default
host-native developer flow stays unchanged.

## Requirements

### Requirement: Portable release preset
The project SHALL provide a portable release configure, build, and test preset that compiles with the host clang
(Clang 21 or newer) and links with lld, using the baseline sysroot for all system headers, libraries, startup files,
and the C++ standard library.

#### Scenario: Configure and build
- **WHEN** a developer configures and builds the portable release preset on the dev box
- **THEN** every product, tool, and test target builds with warnings as errors using Clang 21 or newer and lld

#### Scenario: No host system libraries leak in
- **WHEN** the portable build's compile and link commands are inspected
- **THEN** no system include directory, library directory, or startup file outside the sysroot is used

### Requirement: Host leakage is checked by the portable test suite
The portable test preset SHALL include a host-leakage check, registered only in the portable preset, that fails when
compile or link commands, the compiler's include search list, or the startup files and runtime libraries used by the
link refer to anything outside the sysroot, the source tree, the build tree, and the compiler's own resource
directory. Paths SHALL be judged after symlinks are resolved, and the check SHALL cover include and library search
directories, the GCC installation directory, and absolute static archive, shared library, and object file operands,
including arguments the compiler driver forwards to the linker. It SHALL also fail when a compile command names the
sysroot's own system include directory explicitly as an include directory, and when a sysroot-relative include path
resolves outside the sysroot.

#### Scenario: Portable test run includes the leakage check
- **WHEN** the portable test preset is run
- **THEN** the host-leakage check is among the executed tests and passes on a clean build tree

#### Scenario: Host include directory added
- **WHEN** a target adds an include directory on the build host outside the allowed roots
- **THEN** the host-leakage check fails and names the directory

#### Scenario: Host include directory reached through a symlink
- **WHEN** an include directory inside the source or build tree is a symbolic link to a directory outside the allowed
  roots
- **THEN** the host-leakage check fails and names the resolved directory

#### Scenario: Host GCC installation
- **WHEN** a compile command passes a GCC installation directory outside the allowed roots, in either the joined or
  the separate spelling
- **THEN** the host-leakage check fails and names the directory

#### Scenario: Host library or object operand
- **WHEN** a compile or link line names an absolute static archive, shared library, or object file outside the allowed
  roots
- **THEN** the host-leakage check fails and names the file

#### Scenario: Host library forwarded to the linker
- **WHEN** a link line passes a host library directory or archive through the compiler driver's linker forwarding
  (`-Wl,` or `-Xlinker`)
- **THEN** the host-leakage check fails and names the path

#### Scenario: Explicit sysroot system include
- **WHEN** a compile command passes the sysroot's `usr/include` as an explicit include directory, in any spelling that
  resolves to it
- **THEN** the host-leakage check fails and names the command's source file

#### Scenario: Sysroot-relative include escaping the sysroot
- **WHEN** a compile command passes a sysroot-relative include path whose parent-directory components lead outside the
  sysroot
- **THEN** the host-leakage check fails and names the command's source file

#### Scenario: Host-native test run
- **WHEN** a host-native test preset is run
- **THEN** the host-leakage check is not executed

### Requirement: Host build tools stay native
The portable preset SHALL resolve build-time programs (for example Python and shader compilers used for code
generation) from the build host, while resolving libraries, headers, and pkg-config packages only from the sysroot.

#### Scenario: Shader generation in a portable build
- **WHEN** the portable preset configures targets that run host code-generation tools
- **THEN** those tools are found on the build host and the targets build

#### Scenario: Missing sysroot package
- **WHEN** a pkg-config package required by a target is absent from the sysroot but present on the host
- **THEN** configure fails rather than using the host package

### Requirement: Static C++ runtime in every portable binary
Every executable and shared object produced by the portable preset SHALL link the C++ standard library and the GCC
runtime support library statically, so that no output depends on libstdc++ or libgcc_s at run time.

#### Scenario: Dynamic dependencies of portable outputs
- **WHEN** the dynamic dependencies of presentmon, presentbench2, the Vulkan layer, and the test executables from a
  portable build are listed
- **THEN** none of them lists libstdc++ or libgcc_s

### Requirement: Layer keeps its C++ runtime private
In the portable build the Vulkan layer SHALL keep the statically linked C++ runtime hidden: it SHALL NOT export any
C++ runtime symbol, and no C++ standard library type or exception SHALL cross the layer's loader-facing interface.

#### Scenario: Layer exports
- **WHEN** the dynamic symbol table of the portable layer is listed
- **THEN** only the Vulkan layer entry points are exported, and no libstdc++ or libgcc symbol is exported

### Requirement: Portable outputs behave identically on the build host
Outputs of the portable preset SHALL pass the same unit and integration tests on the build host as the host-native
release preset.

#### Scenario: Unit tests on the dev box
- **WHEN** the unit test suite is run from the portable build tree on the glibc 2.43 dev box
- **THEN** it passes

#### Scenario: Integration tests on the dev box
- **WHEN** the integration test runner is invoked with the portable preset
- **THEN** it passes

### Requirement: Default developer flow unchanged
The existing host-native presets (debug, release, ASan, TSan) SHALL keep their current toolchain, flags, build trees,
and behavior, and SHALL NOT require or acquire the sysroot. Sanitizer builds SHALL remain host-native.

#### Scenario: Clone and build with an existing preset
- **WHEN** a developer clones the repository and configures and builds a host-native preset without network access to
  the snapshot archives
- **THEN** configuration and build succeed and no sysroot is acquired

#### Scenario: Sanitizer preset
- **WHEN** the ASan or TSan preset is configured
- **THEN** it compiles against the host system headers and libraries, not the sysroot

### Requirement: Clear diagnostics for an unsupported host compiler
Configuring the portable preset SHALL fail with an explicit message when the host lacks a compiler or linker that can
target the sysroot (Clang 21 or newer, with GCC-installation selection support, and lld), or when the sysroot, compiler
directory or lld path contains whitespace.

#### Scenario: Clang too old
- **WHEN** the portable preset is configured with a clang older than 21
- **THEN** configure fails with a message stating that Clang 21 or newer is required and the version found

#### Scenario: lld missing
- **WHEN** the portable preset is configured on a host without lld
- **THEN** configure fails with a message stating that lld is required for the portable build

#### Scenario: Whitespace in a toolchain path
- **WHEN** the portable preset is configured with a sysroot, compiler directory or lld path that contains whitespace
- **THEN** configure fails with a message naming the path and, for the sysroot, the `PMON_SYSROOT_CACHE_DIR` remedy

### Requirement: Build tree pins its sysroot cache location
A portable build tree SHALL record the sysroot cache directory resolved on its first configure and SHALL use that
recorded directory on every later configure, including automatic reconfigures started by a build, whatever the
calling environment's cache location override holds. An explicit cache setting on the configure command line SHALL
replace the recorded directory.

#### Scenario: One-shot override on first configure
- **WHEN** a portable tree is first configured with the cache location override set only for that command, and a later
  build from a shell without the override triggers a reconfigure
- **THEN** the reconfigure uses the recorded directory, downloads nothing, and succeeds

#### Scenario: Environment differs from the recorded directory
- **WHEN** a portable tree is reconfigured with the cache location override set to a directory other than the recorded
  one
- **THEN** configure uses the recorded directory and prints a warning naming both directories and how to move the tree
  to the other one

#### Scenario: Explicit cache setting on the command line
- **WHEN** a portable tree is configured with the cache location given on the command line without a type
- **THEN** the tree records that directory as a path cache entry, and a release deploy of the tree accepts it

#### Scenario: Existing tree without a recorded directory
- **WHEN** a portable tree configured before this requirement existed is reconfigured
- **THEN** the directory resolved by that configure is recorded and used from then on

### Requirement: Portable trees reconfigure when the sysroot definition changes
A portable build tree SHALL rerun its configure on the next build when the sysroot manifest or the sysroot acquisition
tool changes, so that a new sysroot key is never silently ignored by an existing tree.

#### Scenario: Acquisition tool changed
- **WHEN** the sysroot acquisition tool changes (for example, its acquisition format version is bumped) and a portable
  tree is built
- **THEN** the build reruns configure before compiling

#### Scenario: Manifest changed
- **WHEN** the sysroot manifest changes and a portable tree is built
- **THEN** the build reruns configure before compiling
