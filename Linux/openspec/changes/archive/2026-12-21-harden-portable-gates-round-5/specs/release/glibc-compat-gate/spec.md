## MODIFIED Requirements

### Requirement: Gate covers every target-facing ELF
The compatibility gate SHALL check every ELF file in the release package (presentmon, presentbench2, and the Vulkan
layer) and every test executable produced by the portable build. An ELF that has dynamic-linking sections (a dynamic
section or version-need section) but no dynamic symbol table SHALL be rejected as malformed rather than treated as a
static executable. A file that uses extended section numbering SHALL be read with its real section count, and an
extended count that is zero or larger than the file SHALL be rejected.

#### Scenario: New shipped binary
- **WHEN** a new executable or shared object is added to the release package
- **THEN** the gate checks it without a separate opt-in

#### Scenario: Dynamic ELF without a dynamic symbol table
- **WHEN** a checked ELF has a dynamic section or version-need section but no dynamic symbol table
- **THEN** the gate fails and reports the file as malformed

#### Scenario: Static ELF
- **WHEN** a checked ELF has no dynamic section, no version-need section and no dynamic symbol table
- **THEN** the gate treats it as static and passes it

#### Scenario: Extended section numbering
- **WHEN** a checked ELF stores its section count in section header 0 and its header count field is zero
- **THEN** the gate reads the real count and applies every dependency, version and export check to the file

#### Scenario: Invalid extended section count
- **WHEN** the header count field is zero and the count in section header 0 is zero or larger than the file
- **THEN** the gate reports the file as unsupported
