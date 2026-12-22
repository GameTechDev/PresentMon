## MODIFIED Requirements

### Requirement: Installer preflight fails closed on damaged metadata
The installer SHALL skip the glibc preflight, with a warning, only when the package has no `BUILD_INFO.json`
(development copies). A `BUILD_INFO.json` that exists, including a dangling symbolic link, and that cannot be read,
is not valid JSON (including a trailing comma), does not record a top-level minimum glibc version, or records a
malformed one, SHALL make the installer exit non-zero before making any change, with a message naming the problem. A
`minGlibc` key inside a nested object SHALL NOT count as the baseline. Reading the baseline SHALL NOT require an
interpreter that a supported target distribution may lack.

#### Scenario: Development copy without metadata
- **WHEN** the installer runs from a package directory without `BUILD_INFO.json`
- **THEN** it prints a warning that the glibc check is skipped and continues

#### Scenario: Metadata without a baseline
- **WHEN** `BUILD_INFO.json` exists but has no minimum glibc version
- **THEN** the installer exits non-zero, names the missing baseline, and changes no files

#### Scenario: Baseline only in a nested object
- **WHEN** `BUILD_INFO.json` has `minGlibc` only inside a nested object
- **THEN** the installer exits non-zero and names the missing baseline

#### Scenario: Nested baseline beside the top-level one
- **WHEN** `BUILD_INFO.json` has a top-level `minGlibc` and another inside a nested object
- **THEN** the installer uses the top-level value

#### Scenario: Unreadable metadata
- **WHEN** `BUILD_INFO.json` exists but is not valid JSON or records a malformed baseline
- **THEN** the installer exits non-zero, names the problem, and changes no files

#### Scenario: Trailing comma
- **WHEN** `BUILD_INFO.json` contains a trailing comma before a closing brace or bracket
- **THEN** the installer exits non-zero and names the damaged metadata

#### Scenario: Dangling metadata link
- **WHEN** `BUILD_INFO.json` is a symbolic link whose target does not exist
- **THEN** the installer exits non-zero, names the unreadable metadata, and does not skip the glibc check

#### Scenario: Host without python
- **WHEN** the installer runs on a host where no python interpreter is installed and the package records baseline
  2.35
- **THEN** the preflight still reads the baseline and compares it with the host glibc
