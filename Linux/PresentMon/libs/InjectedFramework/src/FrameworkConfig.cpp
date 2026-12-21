// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedFramework/FrameworkConfig.h>

#include <InjectedFramework/FrameworkEnvironment.h>

#include <Ipc/Wire.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace pmon::lin::ifr {
bool FrameworkConfig::Requests(const std::string& module) const { return std::ranges::contains(modules, module); }

std::vector<std::string> ParseModuleList(const std::string& text)
{
	std::vector<std::string> modules;
	std::size_t begin = 0;
	while (begin <= text.size()) {
		const std::size_t end = std::min(text.find(',', begin), text.size());
		std::string token;
		for (std::size_t i = begin; i < end; ++i) {
			const auto c = (unsigned char)text[i];
			if (std::isspace(c) == 0) {
				token += (char)std::tolower(c);
			}
		}
		if (!token.empty() && !std::ranges::contains(modules, token)) {
			modules.push_back(std::move(token));
		}
		begin = end + 1;
	}
	return modules;
}

FrameworkConfig ReadFrameworkConfig(const ipc::GraphicsApi api, const EnvLookup& lookup, const ipc::BuildIdentity& build)
{
	const auto value = [&](const char* name) -> std::string {
		const char* raw = lookup(name);
		return raw != nullptr ? std::string(raw) : std::string();
	};
	const char* requested = lookup(kFrameworkModulesEnv);
	return FrameworkConfig{
		.api = api,
		.modules = ParseModuleList(requested != nullptr ? std::string(requested) : std::string(kDefaultModules)),
		.modulesFromEnvironment = requested != nullptr,
		.ipc =
			ipc::ClientConfig{
				.socketSpec = value(ipc::kIpcSocketEnv),
				.api = api,
				.build = build,
			},
	};
}
} // namespace pmon::lin::ifr
