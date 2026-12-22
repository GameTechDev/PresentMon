## MODIFIED Requirements

### Requirement: glibc symbol version ceiling
No checked ELF SHALL require a GLIBC_ symbol version above the baseline, 2.35, nor a GLIBC_ version name that is not a
numeric release (for example `GLIBC_ABI_DT_RELR`, which a link using `-z pack-relative-relocs` requires and glibc 2.35
does not provide). Versions SHALL be compared with all their components, a missing patch component counting as 0.

#### Scenario: Symbol above the baseline
- **WHEN** a checked ELF imports a symbol whose required version is GLIBC_2.36 or later
- **THEN** the gate fails and reports the file, the symbol, and the version

#### Scenario: Symbols at or below the baseline
- **WHEN** every GLIBC_ version required by a checked ELF is 2.35 or older
- **THEN** the glibc ceiling check passes for that file

#### Scenario: Patch version above the baseline
- **WHEN** a checked ELF requires GLIBC_2.35.1
- **THEN** the gate fails and reports the file, the symbol, and the version

#### Scenario: Three-component version below the baseline
- **WHEN** a checked ELF requires GLIBC_2.2.5
- **THEN** the glibc ceiling check passes for that file

#### Scenario: Unrecognized version name
- **WHEN** a checked ELF requires a GLIBC_ version whose name is not a numeric release
- **THEN** the gate fails and reports the file, the symbol, and the version
