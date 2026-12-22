## MODIFIED Requirements

### Requirement: Sysroot is self-contained
Every symbolic link, linker script, and pkg-config file in the sysroot SHALL resolve inside the sysroot, with symbolic
links followed through every directory on the way; nothing in it SHALL refer to files on the build host. A linker
script is any text file the linker accepts in place of a library, whatever its name (`.so` or `.a`). pkg-config values
SHALL be checked after expanding `${variable}` references, including `${pcfiledir}`, and this covers the path
operands of the `Cflags`, `Cflags.private`, `Libs` and `Libs.private` fields as well as variable assignments. No
symbolic link SHALL be dangling. Acquisition SHALL NOT mark a sysroot valid unless it passes these checks.

#### Scenario: No escaping references
- **WHEN** the sysroot tree is scanned for absolute symlink targets, absolute paths in linker scripts, and pkg-config
  prefixes
- **THEN** every reference resolves to a path inside the sysroot

#### Scenario: Escape through a directory link
- **WHEN** a symbolic link's target passes through a directory symbolic link and its parent-directory components lead
  outside the sysroot
- **THEN** the self-containment check reports the link as escaping the sysroot

#### Scenario: pkg-config value escaping through a variable
- **WHEN** a pkg-config value uses `${variable}` or `${pcfiledir}` so that it expands to a path outside the sysroot
- **THEN** the self-containment check reports the file as escaping the sysroot

#### Scenario: pkg-config values that stay inside
- **WHEN** a pkg-config value expands to a path inside the sysroot
- **THEN** the self-containment check does not report it

#### Scenario: pkg-config flag path outside the sysroot
- **WHEN** a `Cflags`, `Cflags.private`, `Libs` or `Libs.private` field holds a path operand (for example `-L/host/lib`,
  `-isystem /host/include`, or `-I${pcfiledir}` with enough parent components to leave the sysroot) that resolves
  outside the sysroot
- **THEN** the self-containment check reports the file

#### Scenario: pkg-config flag paths that stay inside
- **WHEN** every path operand in the pkg-config flag fields resolves inside the sysroot
- **THEN** the self-containment check does not report the file

#### Scenario: Linker script with a static-library name
- **WHEN** a package ships a linker script named like a static library (glibc's `libm.a`) that lists absolute paths
- **THEN** the published sysroot's copy refers only to files inside the sysroot

#### Scenario: Dangling link from an excluded package
- **WHEN** an unpacked development package contains a symbolic link to a file from a package the manifest excludes
- **THEN** the published sysroot contains no such dangling link, and the self-containment check reports any dangling
  link it finds as a violation
