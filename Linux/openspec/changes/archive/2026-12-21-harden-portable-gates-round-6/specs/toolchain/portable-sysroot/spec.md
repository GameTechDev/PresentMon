## MODIFIED Requirements

### Requirement: Sysroot references stay inside the sysroot
Every symbolic link and linker script in the sysroot SHALL resolve inside it, with symbolic links followed through
every directory on the way, and no symbolic link SHALL be dangling. A linker script is any text file the linker
accepts in place of a library, whatever its name (`.so` or `.a`). A root that does not exist or is not a directory
SHALL be reported as a violation, never as self-contained. Acquisition SHALL NOT mark a sysroot valid unless it
passes these checks and the pkg-config variable checks.

#### Scenario: No escaping references
- **WHEN** the sysroot tree is scanned for absolute symlink targets and absolute paths in linker scripts
- **THEN** every reference resolves to a path inside the sysroot

#### Scenario: Escape through a directory link
- **WHEN** a symbolic link's target passes through a directory symbolic link and its parent-directory components lead
  outside the sysroot
- **THEN** the self-containment check reports the link as escaping the sysroot

#### Scenario: Linker script with a static-library name
- **WHEN** a package ships a linker script named like a static library (glibc's `libm.a`) that lists absolute paths
- **THEN** the published sysroot's copy refers only to files inside the sysroot

#### Scenario: Dangling link from an excluded package
- **WHEN** an unpacked development package contains a symbolic link to a file from a package the manifest excludes
- **THEN** the published sysroot contains no such dangling link, and the self-containment check reports any dangling
  link it finds as a violation

#### Scenario: Missing or non-directory root
- **WHEN** the self-containment check is run on a path that does not exist or is a regular file
- **THEN** it reports the root as a violation and the check command exits non-zero without printing `self-contained`
