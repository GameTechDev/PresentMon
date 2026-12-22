# Design

## Context

Follow-up to `harden-portable-gates-round-9` after a tenth review pass. The change is confined to the layer
classification in the glibc gate.

## Goals / Non-Goals

**Goals:**
- The layer's checks never depend on which of several names for one file is kept.

**Non-Goals:**
- Changing de-duplication, which keeps one report per real file.

## Decisions

**Classification looks at the real name too.** `is_layer()` is true when the path's basename or the basename of its
resolved path is `libpmon_vulkan_layer.so`. Alternative: put the classification into the de-duplication key so both
names are kept; rejected because it checks and reports the same file twice. Judging by either name is also the
stricter choice for a file named like the layer that links to something else.

## Risks / Trade-offs

- [A differently named alias of an unrelated file that resolves to the layer name is held to layer rules] -> That file
  is the layer, so the stricter rules are correct.
