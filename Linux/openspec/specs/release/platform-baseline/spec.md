# platform-baseline Specification

## Purpose

Makes a release package declare the minimum platform it supports (the glibc baseline) and makes the installer enforce
it, so that users on unsupported systems get a clear message instead of a silently dropped Vulkan layer.

## Requirements

### Requirement: Package records its glibc baseline
Every release package SHALL record the minimum glibc version it requires in a top-level `MIN_GLIBC` file whose only
content is the version as `MAJOR.MINOR` followed by one newline. Its build metadata (`BUILD_INFO.json`) SHALL also
record that version (`minGlibc`, informational) and an identifier of the sysroot manifest it was built against.

#### Scenario: Inspect build metadata
- **WHEN** `MIN_GLIBC` and `BUILD_INFO.json` in a release package are read
- **THEN** `MIN_GLIBC` contains exactly `2.35` and a newline, and `BUILD_INFO.json` contains the minimum glibc
  version 2.35 and the sysroot manifest identifier

#### Scenario: Baseline matches the gate
- **WHEN** a release package is produced
- **THEN** the version in `MIN_GLIBC` equals the ceiling the compatibility gate enforced for that package

### Requirement: Installer refuses hosts below the baseline
The package installer SHALL compare the host's glibc version with the recorded baseline before making any change, in
both portable and system-install modes, and SHALL exit non-zero with a message naming the host version and the
required version when the host is older.

#### Scenario: Host glibc older than the baseline
- **WHEN** the installer runs on a host with glibc 2.31 and the package baseline is 2.35
- **THEN** it exits non-zero, prints both versions, and creates, modifies, or removes no files

#### Scenario: Host glibc at or above the baseline
- **WHEN** the installer runs on a host with glibc 2.35 or newer
- **THEN** the preflight passes silently and installation proceeds as before

### Requirement: Installer refuses hosts without glibc
The installer SHALL exit non-zero, before making any change, with a message stating that a glibc-based Linux
distribution is required when it cannot determine a host glibc version (for example on musl-based systems).

#### Scenario: musl host
- **WHEN** the installer runs on a host where no glibc version can be determined
- **THEN** it exits non-zero with a message that a glibc-based distribution is required and changes no files

### Requirement: Documentation states the baseline
The user-facing quick start and user guide shipped in the release package SHALL state the minimum supported glibc
version and give an example of distributions that meet it.

#### Scenario: Read the quick start
- **WHEN** a user reads the packaged quick start
- **THEN** it states that glibc 2.35 or newer is required and names Ubuntu 22.04 as the oldest Ubuntu release supported

### Requirement: Installer preflight fails closed on a damaged baseline file
The installer SHALL skip the glibc preflight, with a warning, only when the package has no `MIN_GLIBC` file
(development copies). A `MIN_GLIBC` that exists, including a dangling symbolic link, and that cannot be read or does
not hold exactly one `MAJOR.MINOR` version, SHALL make the installer exit non-zero before making any change, naming the
problem.

#### Scenario: Development copy without metadata
- **WHEN** the installer runs from a package directory without `MIN_GLIBC`
- **THEN** it prints a warning that the glibc check is skipped and continues

#### Scenario: Unreadable baseline file
- **WHEN** `MIN_GLIBC` exists but is a directory or cannot be read
- **THEN** the installer exits non-zero, names the unreadable file, and changes no files

#### Scenario: Malformed baseline
- **WHEN** `MIN_GLIBC` is empty, holds more than one line, or holds anything other than `MAJOR.MINOR`
- **THEN** the installer exits non-zero, names the malformed value, and changes no files

#### Scenario: Dangling baseline link
- **WHEN** `MIN_GLIBC` is a symbolic link whose target does not exist
- **THEN** the installer exits non-zero, names the unreadable file, and does not skip the glibc check

### Requirement: Installer preflight ignores build metadata
The installer preflight SHALL take the baseline only from `MIN_GLIBC` and SHALL NOT read `BUILD_INFO.json`. Reading
the baseline SHALL NOT require an interpreter that a supported target distribution may lack.

#### Scenario: Metadata is not consulted
- **WHEN** `MIN_GLIBC` holds `2.35` and `BUILD_INFO.json` is missing, damaged, or records another `minGlibc`
- **THEN** the preflight compares the host glibc with 2.35

#### Scenario: Host without python
- **WHEN** the installer runs on a host where no python interpreter is installed and the package records baseline
  2.35
- **THEN** the preflight still reads the baseline and compares it with the host glibc
