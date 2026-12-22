# Spec Delta

## MODIFIED Requirements

### Requirement: CI builds the portable preset
The Linux CI workflow SHALL configure and build the portable release preset, so that CI exercises the configuration
that releases ship. In a separate job it SHALL also configure and build the host-native release preset against the
runner's own development packages, so that code paths taken only with newer host headers keep compiling.

#### Scenario: Push to the Linux branch
- **WHEN** a push or pull request touching the Linux product triggers the Linux CI workflow
- **THEN** one job configures and builds the portable release preset and another configures and builds the host-native
  release preset

#### Scenario: Host-only code path breaks
- **WHEN** a change breaks compilation only against the runner's newer host headers (for example a branch guarded by a
  protocol version macro that the sysroot's headers do not define)
- **THEN** the host-native job fails

## ADDED Requirements

### Requirement: CI unit-tests the host-native build
The host-native CI job SHALL run the CI-tagged unit tests and the script tests of the host-native release build and
SHALL fail when any of them fails. It SHALL NOT acquire the sysroot or run the portable-only checks.

#### Scenario: Host-native unit test failure
- **WHEN** a CI-tagged unit test fails only in the host-native release build
- **THEN** the host-native CI job fails

#### Scenario: No sysroot in the host-native job
- **WHEN** the host-native CI job runs
- **THEN** it downloads no sysroot package and runs neither the compatibility gate, the old-glibc runtime test, nor
  the host-leakage check

### Requirement: CI script tests are discovered by pattern
The CI unit-test runner SHALL run every script test under `tests/` whose name ends in `_test.py`, without a hardcoded
list, and SHALL fail when it finds none.

#### Scenario: New script test
- **WHEN** a new `tests/<name>_test.py` is added
- **THEN** the next CI unit-test run executes it without any change to the runner

#### Scenario: No script tests found
- **WHEN** the runner finds no `tests/*_test.py`
- **THEN** it exits non-zero and names the missing tests
