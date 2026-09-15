#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Fail if sibling libs/ sources or public headers include another module outside that module's include/ tree.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LIBS="$ROOT/PresentMon/libs"
MODULES=(CommonUtilities Measurement Aggregation Session Reporting)
fail=0

for mod in "${MODULES[@]}"; do
  dir="$LIBS/$mod"
  [[ -d "$dir" ]] || continue
  while IFS= read -r -d '' file; do
    while read -r inc; do
      for other in "${MODULES[@]}"; do
        [[ "$other" == "$mod" ]] && continue
        if [[ "$inc" == "<${other}/"* ]]; then
          expected="$LIBS/$other/include/$other/"
          rel="${inc#<${other}/}"
          rel="${rel%>}"
          if [[ ! -f "$LIBS/$other/include/$other/$rel" ]]; then
            echo "$file: $inc (not under $other/include/)" >&2
            fail=1
          fi
        fi
      done
    done < <(grep -E '#include <(CommonUtilities|Measurement|Aggregation|Session|Reporting)/' "$file" || true)
  done < <(find "$dir/include" "$dir/src" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)
done

RAPL_PROVIDER_SRC="$ROOT/PresentMon/libs/Measurement/Providers/IntelRaplProvider"
while IFS= read -r -d '' file; do
  [[ "$file" == "$RAPL_PROVIDER_SRC"* ]] && continue
  if grep -qE '#include ["<][^">]*IntelRaplPermission\.h[">]' "$file" 2>/dev/null; then
    echo "$file: includes IntelRaplPermission.h (only IntelRaplProvider/ may include it)" >&2
    fail=1
  fi
done < <(find "$ROOT/PresentMon" "$ROOT/tests" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)

exit "$fail"
