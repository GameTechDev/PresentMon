## MODIFIED Requirements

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
