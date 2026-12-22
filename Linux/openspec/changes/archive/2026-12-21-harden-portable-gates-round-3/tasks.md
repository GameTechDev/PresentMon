# Tasks

## 1. Gate and sysroot checks

- [x] 1.1 Reject a dynamic ELF without `SHT_DYNSYM` in `check-glibc-compat.py`; verify `test_dynamic_elf_without_dynsym_rejected` and `test_static_elf_without_dynamic_sections_still_passes` pass and the real portable-release tree still passes the gate
- [x] 1.2 Expand pkg-config variables and check containment in `sysroot.py`; verify `test_check_flags_pkg_config_paths_that_resolve_outside` passes and the cached sysroot still reports self-contained

## 2. Installer and configure

- [x] 2.1 Read only the top-level `minGlibc` and reject trailing commas in `install.sh`; verify the nested-key and trailing-comma tests pass under both the default awk and busybox awk
- [x] 2.2 Fail the portable configure on whitespace in the sysroot, compiler directory or lld path in `PmonPortableToolchain.cmake`; verify configuring through a space-named sysroot symlink fails with the diagnostic and a normal configure succeeds

## 3. Verification

- [x] 3.1 Run every `tests/*_test.py`; verify all pass, and verify the glibc, host-leakage and sysroot checks are clean on the real build and sysroot
