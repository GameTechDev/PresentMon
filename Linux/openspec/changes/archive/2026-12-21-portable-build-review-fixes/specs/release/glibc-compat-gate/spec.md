# Spec Delta

## MODIFIED Requirements

### Requirement: Needed-library allowlist
Each checked ELF SHALL list only allowlisted shared libraries as needed. The Vulkan layer may need only glibc
components (libc, libm, ld-linux, and legacy split libraries) and the Vulkan loader. Executables may additionally need
wayland-client and xcb.

#### Scenario: Unexpected library
- **WHEN** a checked ELF lists a needed library outside the allowlist
- **THEN** the gate fails and names the file and the library

#### Scenario: Layer needs a windowing library
- **WHEN** the Vulkan layer lists wayland-client or xcb as a needed library
- **THEN** the gate fails and names the layer and the library, even though an executable may need the same library

#### Scenario: Executable needs libdecor
- **WHEN** an executable lists libdecor as a needed library
- **THEN** the gate fails and names the file and the library

### Requirement: Layer export surface
The Vulkan layer SHALL export only its Vulkan loader entry points; the gate SHALL fail if it exports any other symbol.
An exported symbol is any defined dynamic symbol with global, weak, or GNU-unique binding and default or protected
visibility. Every preset, host-native and portable, SHALL link the layer with the same export list the gate enforces.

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

## ADDED Requirements

### Requirement: Release packaging uses the build tree's recorded sysroot
Release packaging SHALL run the old-glibc runtime test against the sysroot recorded in its build tree and SHALL NOT
acquire or select a sysroot on its own. It SHALL exit non-zero before building, without producing a release archive,
when the build tree records no sysroot cache directory.

#### Scenario: Recorded sysroot missing at test time
- **WHEN** the sysroot recorded in the deploy's build tree is not a valid cached sysroot when the runtime test needs it
- **THEN** the deploy exits non-zero, reports the sysroot setup failure, removes its staging directory, and writes no
  release tarball and no deploy history entry

#### Scenario: Deploy environment names another cache
- **WHEN** the deploy runs with the cache location override set to a directory other than the one the build tree
  recorded
- **THEN** the runtime test uses the sysroot under the recorded directory

#### Scenario: No recorded cache directory
- **WHEN** the deploy's configure leaves the build tree without a recorded sysroot cache directory
- **THEN** the deploy exits non-zero before building, names the build tree, the missing setting, and the remedy, and
  writes no release tarball and no deploy history entry
