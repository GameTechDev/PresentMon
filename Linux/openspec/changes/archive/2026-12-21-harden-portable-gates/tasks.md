# Tasks

## 1. Release gates

- [x] 1.1 Reject non-numeric `GLIBC_` version names in `check-glibc-compat.py`; verify the new `GLIBC_ABI_DT_RELR` fixture case in `tests/glibc_gate_test.py` fails the gate and the existing cases still pass
- [x] 1.2 Resolve symlinks, check `--gcc-install-dir` (joined and separate), and check bare absolute library and object operands in `check-host-leakage.py`; verify the new cases in `tests/host_leakage_test.py` pass and the check is clean on the real portable-release build tree

## 2. Sysroot tooling

- [x] 2.1 Replace `trusted=yes` with `signed-by=` pinned keys in `regenerate-sysroot-manifest.sh`, vendor the keys under `scripts/portable/keys/`, and fail on any signature error; verify regeneration reproduces the committed manifest byte for byte and that swapped keys exit non-zero without writing a manifest
- [x] 2.2 Keep excluded packages in the resolved set passed to `minimal_closure()`; verify regeneration still reproduces the committed manifest and `tests/sysroot_closure_test.py` passes
- [x] 2.3 Stop retrying permanent HTTP client errors in `sysroot.py` and correct the backoff comment; verify the new 404 case in `tests/sysroot_acquire_test.py` makes exactly one request

## 3. Verification

- [x] 3.1 Add `from __future__ import annotations` to `tests/deploy_gate_failure_test.py` and run every `tests/*_test.py`; verify all pass
