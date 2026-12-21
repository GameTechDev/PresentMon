// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/EnvironmentEdit.h>

#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::vlay::ses {
/// Empty when `runtimeDirectory` holds both the layer manifest and its library; otherwise a user-facing reason that
/// names the missing file and the `--framework-path` remedy. Only checks regular-file existence, not the loader.
[[nodiscard]] std::optional<std::string> ValidateRuntimeDirectory(const std::string& runtimeDirectory);

/// Environment edits that make Vulkan children load the layer from `runtimeDirectory`: the loader search paths and
/// the instance layer name. Pure: reads no environment, so the session composes these with the inherited values.
[[nodiscard]] std::vector<ifr::EnvironmentEdit> LoaderEnvironmentEdits(const std::string& runtimeDirectory);
} // namespace pmon::lin::vlay::ses
