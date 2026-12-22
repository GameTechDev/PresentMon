# Spec Delta

## MODIFIED Requirements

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

## REMOVED Requirements

### Requirement: Installer preflight fails closed on damaged metadata
**Reason**: The installer no longer parses `BUILD_INFO.json`; the baseline moved to the one-line `MIN_GLIBC` file, so
the JSON structure rules (trailing commas, nested or duplicate keys) no longer apply.
**Migration**: Replaced by "Installer preflight fails closed on a damaged baseline file" and "Installer preflight
ignores build metadata". Packages built before this change ship their own `install.sh` and keep their old preflight.

## ADDED Requirements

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
