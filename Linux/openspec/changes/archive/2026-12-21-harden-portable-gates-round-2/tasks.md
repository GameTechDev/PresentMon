# Tasks

## 1. Leakage and containment checks

- [x] 1.1 Unwrap `-Wl,` and `-Xlinker` arguments and reject escaping `-iwithsysroot` paths in `check-host-leakage.py`; verify the new cases in `tests/host_leakage_test.py` pass and the check is clean on the real portable-release build tree
- [x] 1.2 Use `realpath` containment in `sysroot.py check()`; verify the directory-link escape case in `tests/sysroot_acquire_test.py` is reported and the cached sysroot still reports self-contained

## 2. Download handling

- [x] 2.1 Retry downloads shorter than `Content-Length` and catch `http.client.HTTPException` in `sysroot.py`; verify the truncated-response and incomplete-read tests pass

## 3. Deploy, installer and runtime test

- [x] 3.1 Force `BUILD_TESTING` and `PMON_BUILD_PRESENTBENCH2` on, add `PMON_DEPLOY_CXX`, and route a sysroot setup failure through `deploy_fail_staged` in `deploy-presentmon.sh`, with `docs/COMPILERS.md` updated; verify the new cases in `tests/deploy_gate_failure_test.py` pass
- [x] 3.2 Treat a dangling `BUILD_INFO.json` symlink as present in `install.sh`; verify `test_dangling_build_info_symlink_refused` passes
- [x] 3.3 Run steps in their own session, kill the group on timeout, bound the drain, and print stdout with stderr in `run-old-glibc-runtime-test.py`; verify the new tests in `tests/runtime_confinement_test.py` pass

## 4. Verification

- [x] 4.1 Run every `tests/*_test.py`; verify all pass
