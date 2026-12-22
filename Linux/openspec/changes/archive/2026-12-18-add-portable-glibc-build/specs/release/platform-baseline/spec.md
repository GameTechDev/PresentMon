# Spec Delta

## Purpose

Makes a release package declare the minimum platform it supports (the glibc baseline) and makes the installer enforce
it, so that users on unsupported systems get a clear message instead of a silently dropped Vulkan layer.

## ADDED Requirements

### Requirement: Package records its glibc baseline
Every release package SHALL record, in its build metadata (`BUILD_INFO.json`), the minimum glibc version it requires
and an identifier of the sysroot manifest it was built against.

#### Scenario: Inspect build metadata
- **WHEN** `BUILD_INFO.json` in a release package is read
- **THEN** it contains the minimum glibc version 2.35 and the sysroot manifest identifier

#### Scenario: Baseline matches the gate
- **WHEN** a release package is produced
- **THEN** the recorded minimum glibc version equals the ceiling the compatibility gate enforced for that package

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

### Requirement: Installer preflight fails closed on damaged metadata
The installer SHALL skip the glibc preflight, with a warning, only when the package has no `BUILD_INFO.json`
(development copies). When `BUILD_INFO.json` exists but cannot be read, does not record a minimum glibc version, or
records a malformed one, the installer SHALL exit non-zero before making any change, with a message naming the
problem. Reading the baseline SHALL NOT require an interpreter that a supported target distribution may lack.

#### Scenario: Development copy without metadata
- **WHEN** the installer runs from a package directory without `BUILD_INFO.json`
- **THEN** it prints a warning that the glibc check is skipped and continues

#### Scenario: Metadata without a baseline
- **WHEN** `BUILD_INFO.json` exists but has no minimum glibc version
- **THEN** the installer exits non-zero, names the missing baseline, and changes no files

#### Scenario: Unreadable metadata
- **WHEN** `BUILD_INFO.json` exists but is not valid JSON or records a malformed baseline
- **THEN** the installer exits non-zero, names the problem, and changes no files

#### Scenario: Host without python
- **WHEN** the installer runs on a host where no python interpreter is installed and the package records baseline
  2.35
- **THEN** the preflight still reads the baseline and compares it with the host glibc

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
