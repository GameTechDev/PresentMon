## MODIFIED Requirements

### Requirement: Sysroot is self-contained
Every symbolic link, linker script, and pkg-config file in the sysroot SHALL resolve inside the sysroot, with symbolic
links followed through every directory on the way; nothing in it SHALL refer to files on the build host. A linker
script is any text file the linker accepts in place of a library, whatever its name (`.so` or `.a`). No symbolic link
SHALL be dangling. Acquisition SHALL NOT mark a sysroot valid unless it passes these checks.

#### Scenario: No escaping references
- **WHEN** the sysroot tree is scanned for absolute symlink targets, absolute paths in linker scripts, and pkg-config
  prefixes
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

## ADDED Requirements

### Requirement: Truncated downloads are retried
Acquisition SHALL treat a download that ends before the length the server announced, or that fails with an incomplete
read or another HTTP protocol error, as a transient failure and retry it with the same bounded backoff, ending with
an error that names the package once the attempts are exhausted. It SHALL NOT end with an unhandled exception.

#### Scenario: Response shorter than announced
- **WHEN** the archive closes a package response before the announced length has been sent and later serves it fully
- **THEN** acquisition retries and completes with the verified package

#### Scenario: Incomplete read
- **WHEN** reading a package response fails with an incomplete read on every attempt
- **THEN** acquisition fails with an error naming the package, not a traceback
