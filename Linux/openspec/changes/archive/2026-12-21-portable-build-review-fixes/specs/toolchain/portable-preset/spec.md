# Spec Delta

## ADDED Requirements

### Requirement: Build tree pins its sysroot cache location
A portable build tree SHALL record the sysroot cache directory resolved on its first configure and SHALL use that
recorded directory on every later configure, including automatic reconfigures started by a build, whatever the
calling environment's cache location override holds. An explicit cache setting on the configure command line SHALL
replace the recorded directory.

#### Scenario: One-shot override on first configure
- **WHEN** a portable tree is first configured with the cache location override set only for that command, and a later
  build from a shell without the override triggers a reconfigure
- **THEN** the reconfigure uses the recorded directory, downloads nothing, and succeeds

#### Scenario: Environment differs from the recorded directory
- **WHEN** a portable tree is reconfigured with the cache location override set to a directory other than the recorded
  one
- **THEN** configure uses the recorded directory and prints a warning naming both directories and how to move the tree
  to the other one

#### Scenario: Explicit cache setting on the command line
- **WHEN** a portable tree is configured with the cache location given on the command line without a type
- **THEN** the tree records that directory as a path cache entry, and a release deploy of the tree accepts it

#### Scenario: Existing tree without a recorded directory
- **WHEN** a portable tree configured before this requirement existed is reconfigured
- **THEN** the directory resolved by that configure is recorded and used from then on

### Requirement: Portable trees reconfigure when the sysroot definition changes
A portable build tree SHALL rerun its configure on the next build when the sysroot manifest or the sysroot acquisition
tool changes, so that a new sysroot key is never silently ignored by an existing tree.

#### Scenario: Acquisition tool changed
- **WHEN** the sysroot acquisition tool changes (for example, its acquisition format version is bumped) and a portable
  tree is built
- **THEN** the build reruns configure before compiling

#### Scenario: Manifest changed
- **WHEN** the sysroot manifest changes and a portable tree is built
- **THEN** the build reruns configure before compiling
