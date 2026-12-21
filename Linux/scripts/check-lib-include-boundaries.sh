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

# Product trees only. tests/ may include this header: its probes exist so unit tests can stub them.
RAPL_PROVIDER_SRC="$ROOT/PresentMon/libs/Measurement/Providers/IntelRaplProvider"
while IFS= read -r -d '' file; do
  [[ "$file" == "$RAPL_PROVIDER_SRC"* ]] && continue
  if grep -qE '#include ["<][^">]*IntelRaplPermission\.h[">]' "$file" 2>/dev/null; then
    echo "$file: includes IntelRaplPermission.h (only IntelRaplProvider/ may include it)" >&2
    fail=1
  fi
done < <(find "$ROOT/PresentMon" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)

# Measurement vs overlay separation: both ride the same injected framework and IPC transport, but only the layer
# composition root (shared/VulkanLayer) and Session may see both sides.
#   label;directory;forbidden include regex;excluded path regex;included path regex
# Overlay sources are flat under Overlay/include and Overlay/src, so the Overlay rules select files by name:
#   session half (API-neutral injected framework)  OverlayProto, OverlayChannelClient, OverlaySession, SeriesStore
#   recorder half (presenter side, never injected) OverlayRecorder, OverlayRecorderTypes, OverlayChannelHandler
SEPARATION_RULES=(
  "OverlaySessionHalf;$LIBS/Overlay;#include [<\"]((VulkanLayerCore|vulkan|Measurement|Aggregation|Session|Reporting)/|OverlayRecorder(Types)?\\.h|OverlayChannelHandler\\.h);;/(include|src)/(OverlayProto|OverlayChannelClient|OverlaySession|SeriesStore)\\.(h|cpp)$"
  "OverlayVulkanModule;$LIBS/Overlay;#include [<\"]((Measurement|Aggregation|Session|Reporting)/|OverlayRecorder(Types)?\\.h|OverlayChannelHandler\\.h);;/module/vulkan/"
  "OverlayRecorderHalf;$LIBS/Overlay;#include [<\"](Ui/|InjectedFramework/|VulkanLayerCore/|Session/|Reporting/|vulkan/|OverlaySession\\.h|OverlayChannelClient\\.h|SeriesStore\\.h);;/(include|src)/(OverlayRecorder|OverlayRecorderTypes|OverlayChannelHandler)\\.(h|cpp)$"
  # The Vulkan layer core (InjectedFramework/vulkan) is the adapter host: it knows no module adapter and no overlay.
  "VulkanLayerCore;$LIBS/InjectedFramework/vulkan;#include [<\"]((Overlay|Measurement|Ipc)/|[^\">]*Vulkan[A-Za-z]+Adapter\\.h)"
  "Measurement;$LIBS/Measurement;#include [<\"]Overlay/"
  # The Vulkan session-facing target is host-linked and std-only: it knows no layer core, transport, or product module.
  "VulkanSessionFacing;$LIBS/InjectedFramework/vulkan/session;#include [<\"]((VulkanLayerCore|vulkan|Ipc|Session|Reporting|Aggregation|Measurement|Overlay|Inspection|spdlog|nlohmann)/)"
  # The injected framework and its modules never include the host-linked session-facing target (vulkan/session is excluded).
  "InjectedFrameworkNoSessionFacing;$LIBS/InjectedFramework;#include [<\"]VulkanSession/;/vulkan/session/"
  "InjectedOverlayNoSessionFacing;$LIBS/Overlay;#include [<\"]VulkanSession/;"
  "InjectedInspectionNoSessionFacing;$LIBS/Inspection/module;#include [<\"]VulkanSession/;"
  "InjectedLayerNoSessionFacing;$ROOT/PresentMon/shared/VulkanLayer;#include [<\"]VulkanSession/;"
  # Session links the session-facing Vulkan target, never the layer core; the layer core is the injected side.
  "SessionNoLayerCore;$LIBS/Session;#include [<\"]VulkanLayerCore/;"
  # The injected framework runtime is API-neutral and module-neutral: components plug in through ModuleServices and the explicit Runtime calls.
  "InjectedFramework;$LIBS/InjectedFramework;#include [<\"]((VulkanLayerCore|Overlay|Measurement|Session|Reporting|Aggregation|vulkan|nlohmann)/|Overlay[A-Za-z]*\\.h|SeriesStore\\.h|[^\">]*Vulkan[A-Za-z]+Adapter\\.h);/InjectedFramework/vulkan/"
  # Every provider's Vulkan module (Providers/*/module/vulkan) may use the Vulkan core but not overlay, session, UI, or inspection.
  "ProviderVulkanModule;$LIBS/Measurement/Providers;#include [<\"](Overlay|Session|Ui|Inspection)/|#include [<\"]Overlay[A-Za-z]*\\.h|#include [<\"]SeriesStore\\.h;;/module/vulkan/"
  # The overlay Ui framework (module/ui) knows no product module, transport, or graphics API.
  "Ui;$LIBS/Overlay/module/ui;#include [<\"](InjectedFramework|VulkanLayerCore|Overlay|Measurement|Ipc|Session|vulkan)/|#include [<\"]Overlay[A-Za-z]*\\.h"
  # The shared IPC layer knows no adapter: only its own headers, CommonUtilities, asio, cereal, and platform headers.
  "Ipc;$LIBS/Ipc;#include [<\"](Measurement|Overlay|Session|Reporting|Aggregation|VulkanLayerCore|spdlog|nlohmann)/|#include [<\"]Overlay[A-Za-z]*\\.h"
  # Inspection capture (in the injected framework) reaches the overlay only through the augmentation hook; image encoding is recorder-side.
  "InspectionVulkan;$LIBS/Inspection/module/vulkan;#include [<\"]((Overlay|Measurement|Session|Ui|Inspection)/|stb_|imgui)"
  "InspectionRecorder;$LIBS/Inspection/include;#include [<\"](InjectedFramework|VulkanLayerCore|Overlay|Measurement|vulkan)/"
  "InspectionRecorder;$LIBS/Inspection/src;#include [<\"](InjectedFramework|VulkanLayerCore|Overlay|Measurement|vulkan)/"
)
for rule in "${SEPARATION_RULES[@]}"; do
  IFS=';' read -r label dir pattern exclude only <<<"$rule"
  [[ -d "$dir" ]] || continue
  while IFS= read -r -d '' file; do
    [[ -n "${exclude:-}" && "$file" =~ $exclude ]] && continue
    [[ -n "${only:-}" ]] && ! [[ "$file" =~ $only ]] && continue
    while IFS= read -r hit; do
      echo "$file: $hit ($label must stay separate from the other layer adapter / channel)" >&2
      fail=1
    done < <(grep -E "$pattern" "$file" || true)
  done < <(find "$dir" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)
done

# Session may include only the OverlayRecorder facade (<OverlayRecorder.h>), never other overlay headers or recorder internals.
while IFS= read -r -d '' file; do
  while IFS= read -r hit; do
    if [[ "$hit" == *'OverlayRecorder.h>'* || "$hit" == *'OverlayRecorder.h"'* ]]; then
      continue
    fi
    echo "$file: $hit (Session may include only <OverlayRecorder.h>)" >&2
    fail=1
  done < <(grep -E '#include [<\"]OverlayRecorder[A-Za-z]*\.h' "$file" || true)
done < <(find "$LIBS/Session" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)

# Recorder-side Measurement consumes API-neutral events only; the Vulkan layer API stays in the injected half of each
# provider (Providers/*/module/vulkan) and the injected framework composition root.
while IFS= read -r -d '' file; do
  [[ "$file" == */Providers/*/module/vulkan/* ]] && continue
  while IFS= read -r hit; do
    echo "$file: $hit (Measurement must not include VulkanLayerCore)" >&2
    fail=1
  done < <(grep -E '#include [<"]VulkanLayerCore/' "$file" || true)
done < <(find "$LIBS/Measurement" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)

# Product UI goes through the retained component framework: only its backend adapter and the Vulkan renderer that
# consumes ImDrawData may include ImGui.
IMGUI_ALLOWED=("$LIBS/Overlay/module/ui/src/backend/" "$LIBS/Overlay/module/vulkan/")
while IFS= read -r -d '' file; do
  allowed=0
  for prefix in "${IMGUI_ALLOWED[@]}"; do
    [[ "$file" == "$prefix"* ]] && allowed=1
  done
  [[ "$allowed" == 1 ]] && continue
  while IFS= read -r hit; do
    echo "$file: $hit (imgui.h only in Overlay/module/ui/src/backend/ and Overlay/module/vulkan/)" >&2
    fail=1
  done < <(grep -E '#include [<"]imgui[^">]*\.h[">]' "$file" || true)
done < <(find "$ROOT/PresentMon/libs" "$ROOT/PresentMon/shared" "$ROOT/PresentMon/apps" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)

# Code linked into the Vulkan layer (injected framework) must not use the recorder-only JSON library; in-layer JSONL is
# hand-formatted by CommonUtilities/diag. The Overlay tree is scanned except its recorder half (never injected).
FRAMEWORK_TREES=(
  "$LIBS/CommonUtilities"
  "$LIBS/InjectedFramework"
  "$LIBS/Overlay"
  "$LIBS/Inspection/module/vulkan"
  "$ROOT/PresentMon/shared/VulkanLayer"
)
# A provider with an injected module (Providers/*/module) links its module and its public headers into the injected
# framework, so both trees are checked for every such provider.
for provider_dir in "$LIBS"/Measurement/Providers/*/; do
  [[ -d "${provider_dir}module" ]] || continue
  FRAMEWORK_TREES+=("${provider_dir}module")
  [[ -d "${provider_dir}include" ]] && FRAMEWORK_TREES+=("${provider_dir}include")
done
for dir in "${FRAMEWORK_TREES[@]}"; do
  [[ -d "$dir" ]] || continue
  while IFS= read -r -d '' file; do
    case "$file" in
      */Overlay/*/OverlayRecorder*|*/Overlay/*/OverlayChannelHandler*) continue ;;
    esac
    while IFS= read -r hit; do
      echo "$file: $hit (nlohmann/json, stb, and the inspection recorder library are recorder-only; code linked into the injected framework must not include them)" >&2
      fail=1
    done < <(grep -E '#include [<"](nlohmann/|stb_|Inspection/(InspectionChannelHandler|SurfaceImage)\.h)' "$file" || true)
  done < <(find "$dir" -type f \( -name '*.cpp' -o -name '*.h' \) -print0 2>/dev/null)
done

exit "$fail"
