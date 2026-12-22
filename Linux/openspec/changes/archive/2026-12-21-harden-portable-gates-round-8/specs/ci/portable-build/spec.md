## MODIFIED Requirements

### Requirement: CI uses clang 21
The Linux CI job SHALL compile with clang 21 so that its compiler matches the development toolchain and accepts the
GCC 15.2 libstdc++ headers supplied by the sysroot. The compiler and linker SHALL be installed from the LLVM apt
repository using a signing key committed in the repository and checked against a pinned fingerprint, and CI SHALL NOT
download and execute an installer script.

#### Scenario: Compiler version in CI
- **WHEN** the CI configure step runs
- **THEN** CMake reports a Clang 21 C++ compiler

#### Scenario: Repository key does not match the pin
- **WHEN** the committed LLVM repository key is replaced by a key with another fingerprint, or by a file with more than
  one primary key
- **THEN** the toolchain install step fails before apt is configured to trust it

#### Scenario: No downloaded installer
- **WHEN** the CI workflow is read
- **THEN** it runs no script fetched from a remote host
