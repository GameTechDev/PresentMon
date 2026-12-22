## MODIFIED Requirements

### Requirement: Gate covers every target-facing ELF
The compatibility gate SHALL check every ELF file in the release package (presentmon, presentbench2, and the Vulkan
layer) and every test executable produced by the portable build. An ELF that has dynamic-linking sections (a dynamic
section or version-need section) but no dynamic symbol table SHALL be rejected as malformed rather than treated as a
static executable.

#### Scenario: New shipped binary
- **WHEN** a new executable or shared object is added to the release package
- **THEN** the gate checks it without a separate opt-in

#### Scenario: Dynamic ELF without a dynamic symbol table
- **WHEN** a checked ELF has a dynamic section or version-need section but no dynamic symbol table
- **THEN** the gate fails and reports the file as malformed

#### Scenario: Static ELF
- **WHEN** a checked ELF has no dynamic section, no version-need section and no dynamic symbol table
- **THEN** the gate treats it as static and passes it
