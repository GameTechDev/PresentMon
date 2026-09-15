# Isolated unit tests (header replacement)

Production `.cpp` files are compiled into dedicated executables with dependency headers replaced via shadow files in each fixture’s `mocks/` directory (`BEFORE` production includes). Product code is not templated or virtualized for tests.

## Layout under `tests/unit/`

| Location | Contents |
|----------|----------|
| `tests/unit/*.cpp` | Monolith unit tests (`presentmon_linux_unit_tests`) — no mocks |
| `tests/unit/isolated/<fixture>/` | One isolated component: `test.cpp`, stub `.cpp`, control headers, `mocks/` shadow tree |

Example fixture:

```
tests/unit/isolated/session_report_writer/
  test.cpp
```

Only headers under that fixture’s `mocks/` are substituted; other `#include`s use production paths. Fixtures that no longer need shadow headers omit `mocks/` and `MOCK_IMPL`.

## Adding a fixture

1. Create `tests/unit/isolated/<name>/` with `test.cpp`, `mocks/…` shadow headers, and stub implementation(s).
2. Register with `pmon_isolated_fixture()` in [`CMakeLists.txt`](CMakeLists.txt).
3. Tag cases with `[unit][isolated][…]` (CTest label `unit`).

## ODR and linking

- Do not link a static library that already contains the same UUT object file.
- Link `pmon_measurement` for types; add `spdlog::spdlog` when the UUT references spdlog symbols.
- Keep each shadow header’s API surface minimal (symbols the UUT actually uses).

## Running

```bash
ctest -L unit --output-on-failure
./presentmon_isolated_session_report_writer_test '[isolated][reporting]'
```
