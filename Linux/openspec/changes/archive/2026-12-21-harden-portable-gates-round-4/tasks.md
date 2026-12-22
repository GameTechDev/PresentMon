# Tasks

## 1. pkg-config flag fields

- [x] 1.1 Validate the path operands of `Cflags`, `Cflags.private`, `Libs` and `Libs.private` in `_pc_violations` in `sysroot.py`; verify `test_check_flags_pkg_config_flag_paths_outside` passes
- [x] 1.2 Run every `tests/*_test.py`; verify all pass and the real cached sysroot still reports self-contained
