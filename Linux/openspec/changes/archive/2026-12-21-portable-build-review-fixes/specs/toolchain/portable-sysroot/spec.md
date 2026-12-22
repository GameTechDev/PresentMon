# Spec Delta

## MODIFIED Requirements

### Requirement: Sysroot provides the glibc 2.35 baseline and GCC 15.2 C++ runtime
The sysroot SHALL contain Ubuntu 22.04 glibc 2.35 (headers, link-time libraries, runtime loader and libraries), Linux
UAPI headers (including `drm/xe_drm.h`, which the base distribution's headers lack and an overlay supplies), GCC 15.2
libstdc++ and libgcc development files built for Ubuntu 22.04, and the development and runtime
files of every system library the product, presentbench2, and tests link (Vulkan loader, wayland-client, xcb, and
their link-time dependencies).

#### Scenario: Baseline glibc version
- **WHEN** the sysroot's C library is queried for its version
- **THEN** it reports glibc 2.35

#### Scenario: C++ runtime version
- **WHEN** the sysroot's libstdc++ headers are queried for their GCC release
- **THEN** they report GCC 15.2

#### Scenario: No unused windowing library
- **WHEN** the committed manifest is read
- **THEN** it pins no libdecor package and lists none among its top-level packages

## REMOVED Requirements

### Requirement: Sysroot is self-contained
**Reason**: Its pkg-config flag-field rule (`Cflags`, `Libs` and their `.private` forms) duplicated the host-leakage
check, which judges the flags that actually reach the build. The remaining rules are unchanged.
**Migration**: Replaced by "Sysroot references stay inside the sysroot" (symbolic links, linker scripts, dangling
links, acquisition gating) and "pkg-config variables stay inside the sysroot". Flag-field paths are covered by the
host-leakage check in `toolchain/portable-preset`.

## ADDED Requirements

### Requirement: Sysroot references stay inside the sysroot
Every symbolic link and linker script in the sysroot SHALL resolve inside it, with symbolic links followed through
every directory on the way, and no symbolic link SHALL be dangling. A linker script is any text file the linker
accepts in place of a library, whatever its name (`.so` or `.a`). Acquisition SHALL NOT mark a sysroot valid unless
it passes these checks and the pkg-config variable checks.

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

### Requirement: pkg-config variables stay inside the sysroot
Every pkg-config variable assignment in the sysroot SHALL be relative and SHALL resolve inside the sysroot after
expanding `${variable}` references, including `${pcfiledir}`. The path operands of `Cflags` and `Libs` fields are not
judged here; the host-leakage check judges the flags that reach the build.

#### Scenario: pkg-config value escaping through a variable
- **WHEN** a pkg-config variable assignment uses `${variable}` or `${pcfiledir}` so that it expands to a path outside
  the sysroot
- **THEN** the self-containment check reports the file as escaping the sysroot

#### Scenario: pkg-config values that stay inside
- **WHEN** a pkg-config variable assignment expands to a path inside the sysroot
- **THEN** the self-containment check does not report it

#### Scenario: Absolute pkg-config variable
- **WHEN** a pkg-config variable assignment holds an absolute path
- **THEN** the self-containment check reports the file

#### Scenario: pkg-config flag field with a host path
- **WHEN** a pkg-config `Cflags` or `Libs` field names a path outside the sysroot and a portable target uses that
  package
- **THEN** the host-leakage check of the portable test suite fails and names the path
