// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanSession/LoaderEnvironment.h"

#include "VulkanSession/LayerIdentity.h"

#include <filesystem>
#include <format>

namespace fs = std::filesystem;

namespace pmon::lin::vlay::ses {
using Mode = ifr::EnvironmentEdit::Mode;

std::optional<std::string> ValidateRuntimeDirectory(const std::string& runtimeDirectory)
{
	// Both artifacts must exist: the loader reads the manifest, and the manifest points at the library next to it.
	const fs::path dir(runtimeDirectory);
	for (const char* file : {kManifestFileName, kLibraryFileName}) {
		std::error_code ec;
		if (!fs::is_regular_file(dir / file, ec)) {
			return std::format("Vulkan layer directory '{}' has no {} (use --framework-path)", dir.string(), file);
		}
	}
	return std::nullopt;
}

std::vector<ifr::EnvironmentEdit> LoaderEnvironmentEdits(const std::string& runtimeDirectory)
{
	// Order matches the historical child environment. Every entry prepends, so the runtime directory wins over any
	// inherited entry and entries already composed by other methods are kept after it.
	return {
		ifr::EnvironmentEdit{.name = "VK_LAYER_PATH", .value = runtimeDirectory, .mode = Mode::PrependPath},
		ifr::EnvironmentEdit{.name = "VK_ADD_LAYER_PATH", .value = runtimeDirectory, .mode = Mode::PrependPath},
		ifr::EnvironmentEdit{.name = "LD_LIBRARY_PATH", .value = runtimeDirectory, .mode = Mode::PrependPath},
		ifr::EnvironmentEdit{.name = "VK_INSTANCE_LAYERS", .value = kLayerName, .mode = Mode::PrependPath},
	};
}
} // namespace pmon::lin::vlay::ses
