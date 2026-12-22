## MODIFIED Requirements

### Requirement: Layer export surface
The Vulkan layer SHALL export only its Vulkan loader entry points; the gate SHALL fail if it exports any other symbol.
An exported symbol is any defined dynamic symbol with global, weak, or GNU-unique binding and default or protected
visibility. Every preset, host-native and portable, SHALL link the layer with the same export list the gate enforces.
The layer SHALL be identified by its own file name or by the name of the file a symbolic link to it resolves to, so
that a link which survives de-duplication cannot exempt it from the layer rules.

#### Scenario: Extra export
- **WHEN** the layer's dynamic symbol table contains a defined global symbol that is not a Vulkan layer entry point
- **THEN** the gate fails and names the symbol

#### Scenario: GNU-unique export
- **WHEN** the layer's dynamic symbol table contains a defined GNU-unique symbol, such as a C++ runtime template
  static
- **THEN** the gate fails and names the symbol

#### Scenario: Protected export
- **WHEN** the layer's dynamic symbol table contains a defined global symbol with protected visibility that is not a
  Vulkan layer entry point
- **THEN** the gate fails and names the symbol

#### Scenario: Host-native layer surface
- **WHEN** the layer built by a host-native release or debug preset is checked by the gate
- **THEN** the layer-surface rule passes: it exports exactly the entry points in the export list

#### Scenario: Symlink alias of the layer
- **WHEN** a directory holds the layer and a symbolic link to it whose name sorts before the layer's
- **THEN** the gate applies the layer's needed-library allowlist and export-surface rules to that file
