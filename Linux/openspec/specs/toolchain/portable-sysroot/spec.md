# portable-sysroot Specification

## Purpose

Defines the reproducible old-glibc sysroot that portable builds compile and link against: what it contains, how it is
pinned, how it is acquired without containers or root, how it is cached, and how acquisition failures are reported.

## Requirements

### Requirement: Sysroot is defined by a pinned manifest
The sysroot SHALL be defined by a version-controlled manifest that pins every package by name, exact version,
SHA-256 digest, and a download URL on a timestamped snapshot archive (the Ubuntu archive snapshot service and the
Launchpad PPA snapshot service). The same manifest SHALL always produce identical sysroot contents.

#### Scenario: Two acquisitions from the same manifest
- **WHEN** the sysroot is acquired twice from the same manifest, on different machines or after deleting the cache
- **THEN** both resulting sysroot trees have identical file lists and file contents

#### Scenario: Manifest change produces a new sysroot
- **WHEN** any manifest entry changes
- **THEN** the next portable configure acquires a new sysroot instead of reusing the previous one

#### Scenario: Acquisition format change produces a new sysroot
- **WHEN** the acquisition logic changes in a way that produces a different tree from the same manifest, and its
  acquisition format version is bumped accordingly
- **THEN** the next portable configure acquires a new sysroot instead of reusing one published by the older logic

### Requirement: Manifest pins only what the build needs
The manifest SHALL pin only packages that supply files needed to compile and link the portable build, the runtime
libraries the old-glibc runtime test executes against, the overlay packages, and the library packages those need at
link time or for pkg-config resolution. It SHALL NOT pin interpreters, package-management or archiving tools, build-time
programs that the build host supplies, or packages required only by those.

#### Scenario: No tool packages in the sysroot
- **WHEN** the sysroot is acquired from the committed manifest
- **THEN** it contains no python, perl, dpkg, debconf, or tar package contents

#### Scenario: Minimal sysroot builds and tests
- **WHEN** the portable preset is configured, built, and tested against the sysroot from the committed manifest
- **THEN** the build, the unit tests, the compatibility gate, the old-glibc runtime test, and the host-leakage check
  pass

### Requirement: Newer kernel headers come only from pinned overlay files
When the base distribution's Linux UAPI headers lack an interface the product needs, the manifest MAY declare an
overlay: a pinned package (same name, version, SHA-256, and snapshot URL rules as any package) from which only
explicitly listed files are taken, each to a listed destination under the sysroot's `usr/include`. Acquisition SHALL
NOT unpack any other file of an overlay package and SHALL fail when a listed file is missing from the package or its
destination already exists in the sysroot.

#### Scenario: Overlay file provided
- **WHEN** the sysroot is acquired from a manifest that declares `drm/xe_drm.h` as an overlay file
- **THEN** `usr/include/drm/xe_drm.h` exists in the sysroot and no other file of the overlay package does

#### Scenario: Overlay conflicts with a base package
- **WHEN** an overlay destination already exists after the base packages are unpacked
- **THEN** acquisition fails naming the overlay package and the destination, and leaves no sysroot marked valid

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

### Requirement: Rootless, container-free acquisition
Acquiring the sysroot SHALL need only network access and common archive tools (an HTTP client, a SHA-256 tool, and a
Debian package extractor or `ar` plus `tar` with zstd support). It SHALL NOT need root, a container runtime, or the
host's package manager, and SHALL work on any x86-64 Linux build host.

#### Scenario: Acquisition on a non-Debian host
- **WHEN** a developer on an Arch-based host without apt, dpkg, podman, or docker runs the first portable configure
- **THEN** the sysroot is acquired and the configure succeeds

#### Scenario: Acquisition without privileges
- **WHEN** the first portable configure runs as an unprivileged user that is not in any container-runtime group
- **THEN** the sysroot is acquired without prompting for elevation

### Requirement: Automatic acquisition on first portable configure
The first configure of a portable preset SHALL acquire the sysroot automatically when no valid cached copy for the
current manifest exists. Later configures SHALL reuse the cached copy without network access.

#### Scenario: First configure
- **WHEN** a portable preset is configured on a clean checkout with network access
- **THEN** the sysroot is downloaded, verified, and unpacked, and configuration continues

#### Scenario: Offline reconfigure
- **WHEN** a portable preset is configured again without network access and a valid cached sysroot exists
- **THEN** configuration succeeds using the cached sysroot

### Requirement: Sysroot cache is shared and survives build tree deletion
The sysroot SHALL be cached outside every build tree and outside the source tree, by default in a per-user cache
shared by all clones and worktrees, keyed by the manifest contents and the acquisition format version. The cache
location SHALL be overridable, and deleting build trees SHALL NOT force a new download. Every consumer that keys on the
sysroot (including CI caching) SHALL use the same key, obtained from the acquisition tool.

#### Scenario: Build tree removed
- **WHEN** a portable build tree is deleted and the preset is configured again
- **THEN** the cached sysroot is reused without downloading

#### Scenario: Second worktree
- **WHEN** a second clone or worktree with the same manifest configures the portable preset
- **THEN** it reuses the sysroot already cached by the first without downloading

#### Scenario: Overridden cache location
- **WHEN** the cache location override is set (as CI does)
- **THEN** the sysroot is acquired into and reused from that location

### Requirement: Concurrent acquisitions are safe
Concurrent portable configures that need the same sysroot SHALL NOT corrupt it or observe it half-written: one
acquires while others wait, and a sysroot becomes visible only after it is complete and verified.

#### Scenario: Two configures at once
- **WHEN** two portable configures from different worktrees start at the same time with an empty cache
- **THEN** the sysroot is acquired once, both configures succeed, and both use the same complete sysroot

### Requirement: Acquisition failures are explicit
Acquisition SHALL fail the configure with a message naming the failed package and the cause when a download fails, a
digest does not match, or a required extraction tool is missing. A partially acquired sysroot SHALL never be treated
as valid.

#### Scenario: Digest mismatch
- **WHEN** a downloaded package does not match its pinned SHA-256 digest
- **THEN** configure fails, names the package and the digest mismatch, and leaves no sysroot marked valid

#### Scenario: Missing extraction tool
- **WHEN** no supported package extractor is available on the host
- **THEN** configure fails with a message naming the missing tool

#### Scenario: Interrupted acquisition
- **WHEN** acquisition is interrupted partway and configure is run again
- **THEN** acquisition restarts and does not use the partial tree

### Requirement: Maintainer manifest regeneration
A maintainer-only tool SHALL regenerate the manifest from a list of top-level packages and a snapshot timestamp,
resolving the minimal dependency closure defined by "Manifest pins only what the build needs" and recording versions,
digests, and URLs. It SHALL run unprivileged on a Debian- or Ubuntu-family host and is not needed to consume the
manifest.

#### Scenario: Regenerate at a new snapshot
- **WHEN** a maintainer runs the regeneration tool with a newer snapshot timestamp
- **THEN** it rewrites the manifest with pinned entries for the minimal dependency closure and for every declared
  overlay package, and no root is required

### Requirement: Regeneration rejects tool packages
The regeneration tool SHALL fail rather than write a manifest whose closure contains an interpreter, a
package-management tool, or an archiver.

#### Scenario: Regeneration rejects a tool package
- **WHEN** a maintainer regenerates the manifest with top-level packages whose dependency closure pulls in an
  interpreter, a package-management tool, or an archiver
- **THEN** regeneration fails naming the offending package and does not rewrite the manifest

### Requirement: Manifest regeneration authenticates the snapshot indexes
Regenerating the manifest SHALL verify every snapshot package index it reads against pinned signing keys for the
Ubuntu archive and the toolchain PPA, and SHALL write no manifest when any index fails verification. The digests taken
from the indexes become the manifest that every portable build trusts.

#### Scenario: Indexes verify
- **WHEN** the manifest is regenerated and every snapshot index is signed by its pinned key
- **THEN** the manifest is written

#### Scenario: Index fails verification
- **WHEN** a snapshot index is unsigned or signed by a key other than the pinned one
- **THEN** regeneration exits non-zero, reports the verification failure, and writes no manifest

### Requirement: Permanent download failures are not retried
Acquisition SHALL fail promptly, naming the package, when a download fails with a client error that retrying cannot
fix. It SHALL keep retrying transient failures (timeouts, request timeout, rate limiting, and server errors) with
bounded backoff.

#### Scenario: Package not found
- **WHEN** the archive answers a package request with HTTP 404 or 403
- **THEN** acquisition fails after that single request without waiting to retry

#### Scenario: Transient server error
- **WHEN** the archive answers a package request with a server error and later succeeds
- **THEN** acquisition retries with backoff and completes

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
