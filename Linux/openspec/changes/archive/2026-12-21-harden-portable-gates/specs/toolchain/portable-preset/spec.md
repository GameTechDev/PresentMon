## MODIFIED Requirements

### Requirement: Host leakage is checked by the portable test suite
The portable test preset SHALL include a host-leakage check, registered only in the portable preset, that fails when
compile or link commands, the compiler's include search list, or the startup files and runtime libraries used by the
link refer to anything outside the sysroot, the source tree, the build tree, and the compiler's own resource
directory. Paths SHALL be judged after symlinks are resolved, and the check SHALL cover include and library search
directories, the GCC installation directory, and absolute static archive, shared library, and object file operands. It
SHALL also fail when a compile command names the sysroot's own system include directory explicitly as an include
directory.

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

#### Scenario: Explicit sysroot system include
- **WHEN** a compile command passes the sysroot's `usr/include` as an explicit include directory, in any spelling that
  resolves to it
- **THEN** the host-leakage check fails and names the command's source file

#### Scenario: Host-native test run
- **WHEN** a host-native test preset is run
- **THEN** the host-leakage check is not executed
