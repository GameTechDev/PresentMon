# Tasks

## 1. glibc patch versions

- [x] 1.1 Compare three-component versions in `check-glibc-compat.py`; verify `test_patch_version_above_baseline_rejected` and `test_three_component_version_below_baseline_passes` pass and the real portable-release tree still passes the gate

## 2. CI toolchain install

- [x] 2.1 Add `scripts/ci/install-llvm.sh` and the committed key `scripts/ci/keys/apt-llvm-org.asc`, and use the script in both CI jobs in place of `llvm.sh`; verify `python3 tests/install_llvm_test.py` passes and the repository's InRelease verifies against the committed key with `gpgv`

## 3. Documentation and verification

- [x] 3.1 Correct the confinement limits in the `run-old-glibc-runtime-test.py` documentation; verify a library without an initializer still produces a `calling init:` record under the glibc 2.35 loader
- [x] 3.2 Run every `tests/*_test.py` and `./scripts/run-ci-unit-tests.sh` on a host-native tree; verify all pass
