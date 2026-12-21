// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/Commands.h>

#include <nlohmann/json.hpp>

#include "CaptureSessionErrors.h"
#include <Ipc/Inspection.h>
#include <Inspection/InspectionChannelHandler.h>
#include <Ipc/RemoteControl.h>

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace pmon::lin::ses {
using json = nlohmann::json;

namespace {
/// Answer deadline of one request. It covers the server's wait for the armed present (up to 5 s) plus PNG encoding.
constexpr int kRequestTimeoutMs = 15000;

/// Command line of the capture that owns remote control `spec`, NUL separators shown as spaces; empty when /proc
/// cannot be read.
[[nodiscard]] std::string CaptureCommandLine_(const std::string& spec)
{
	const std::string pidText = ipc::RemoteControlSpecPidText(spec);
	if (pidText.empty()) {
		return {};
	}
	std::ifstream cmdline("/proc/" + pidText + "/cmdline", std::ios::binary);
	std::string text((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
	std::replace(text.begin(), text.end(), '\0', ' ');
	while (!text.empty() && text.back() == ' ') {
		text.pop_back();
	}
	return text;
}

/// The single live remote control endpoint of this user, found by auto-discovery. Several live captures are refused
/// with their pids and command lines, since the command cannot tell which one the user means.
[[nodiscard]] std::string ResolveRemoteControlEndpoint_()
{
	const std::vector<std::string> specs = ipc::DiscoverRemoteControlEndpoints();
	if (specs.empty()) {
		ThrowCaptureSessionError("no presentmon capture is listening for snapshot or dump (start a capture with "
								 "--enable-snapshot or --agent-mode)",
								 1);
	}
	if (specs.size() > 1) {
		std::string list;
		for (const std::string& spec : specs) {
			list += std::format("\n  pid {}: {}", ipc::RemoteControlSpecPidText(spec), CaptureCommandLine_(spec));
		}
		ThrowCaptureSessionError(
			std::format("{} presentmon captures are listening; close all but one, then retry:{}", specs.size(), list),
			1);
	}
	return specs.front();
}

/// Connects to `spec`, mapping connection failures to SessionError.
[[nodiscard]] std::unique_ptr<ipc::RemoteControlClient> ConnectRemoteControl_(const std::string& spec)
{
	try {
		return std::make_unique<ipc::RemoteControlClient>(spec);
	} catch (const ipc::RemoteControlError& e) {
		ThrowCaptureSessionError(e.what(), 1);
	}
}

/// Where one request writes: every file is `dir / (prefix + name)`.
struct BundleTarget_
{
	/// Absolute, existing directory the recorder writes into.
	std::filesystem::path dir;
	/// File name prefix `<name>_` from `--outname` (empty when the name is empty, as after a trailing slash).
	std::string prefix;
};

/// Splits `--outname` into its directory (created when needed, absolute, as the server requires) and the file name
/// prefix `<name>_`.
[[nodiscard]] BundleTarget_ PrepareBundle_(const std::filesystem::path& outName)
{
	if (outName.empty()) {
		ThrowCaptureSessionError("--outname must name a file or a directory", 2);
	}
	std::error_code ec;
	const std::filesystem::path full = std::filesystem::absolute(outName, ec);
	if (ec) {
		ThrowCaptureSessionError(std::format("could not resolve '{}': {}", outName.string(), ec.message()), 1);
	}
	const std::string stem = full.filename().string();
	BundleTarget_ target{.dir = full.parent_path(), .prefix = stem.empty() ? std::string{} : stem + "_"};
	std::filesystem::create_directories(target.dir, ec);
	if (ec) {
		ThrowCaptureSessionError(
			std::format("could not create bundle directory '{}': {}", target.dir.string(), ec.message()), 1);
	}
	return target;
}

/// One request for `command` that writes into `target`.
[[nodiscard]] ipc::RemoteControlRequest MakeRequest_(const BundleTarget_& target, const ipc::RemoteCommand command,
													 const uint32_t sections, const bool bestEffort)
{
	return ipc::RemoteControlRequest{
		.requestId = 1,
		.client =
			ipc::BoundedString<64>(command == ipc::RemoteCommand::Snapshot ? "presentmon snapshot" : "presentmon dump"),
		.artifactDir = ipc::LongText{target.dir.string()},
		.artifactPrefix = ipc::LongText{target.prefix},
		.command = command,
		.sections = sections,
		.bestEffort = bestEffort,
	};
}

/// Sends `request` and returns the answer document; throws SessionError when the endpoint refuses it or does not
/// answer.
[[nodiscard]] json Request_(ipc::RemoteControlClient& client, const ipc::RemoteControlRequest& request)
{
	std::string text;
	try {
		text = client.RequestDocument(request, kRequestTimeoutMs);
	} catch (const ipc::RemoteControlError& e) {
		ThrowCaptureSessionError(e.what(), 1);
	}
	json document = json::parse(text, nullptr, false);
	if (document.is_discarded()) {
		ThrowCaptureSessionError("the remote control answer is not valid JSON", 1);
	}
	if (document.contains("error")) {
		const json& error = document["error"];
		ThrowCaptureSessionError(std::format("the remote control endpoint refused the request: {}",
											 error.is_string() ? error.get<std::string>() : error.dump()),
								 1);
	}
	return document;
}

/// Member `key` of `object`, or null when absent.
[[nodiscard]] const json* Member_(const json& object, const std::string& key)
{
	const auto it = object.find(key);
	return it != object.end() ? &*it : nullptr;
}

/// The captured entry of `token` (ui_tree, metrics, swapchain, overlay, composed) in the answer, or null when the
/// section was not captured.
[[nodiscard]] const json* CapturedSection_(const json& document, const std::string& token)
{
	const json* inspection = Member_(document, "inspection");
	const json* sections = inspection ? Member_(*inspection, "sections") : nullptr;
	if (!sections) {
		return nullptr;
	}
	for (const json& section : *sections) {
		if (section.value("section", std::string{}) == token) {
			return &section;
		}
	}
	return nullptr;
}

/// Why `token` was not captured, from the answer's unavailable list.
[[nodiscard]] std::string UnavailableReason_(const json& document, const std::string& token)
{
	const json* inspection = Member_(document, "inspection");
	const json* unavailable = inspection ? Member_(*inspection, "unavailable") : nullptr;
	if (unavailable) {
		for (const json& failure : *unavailable) {
			if (failure.value("section", std::string{}) == token) {
				return failure.value("reason", std::string("no reason given"));
			}
		}
	}
	return "the answer does not report this section";
}

/// Gives every node of a `pmon.ui_tree` document the frame it belongs to, so one node alone correlates with pixels.
/// Throws json::exception on a malformed tree.
void StampNodes_(json& tree)
{
	for (json& node : tree.at("nodes")) {
		node["generation"] = tree.value("generation", (uint64_t)0);
		node["surface_id"] = tree.value("surface_id", (uint64_t)0);
		node["present_serial"] = tree.value("present_serial", (uint64_t)0);
	}
}

/// Writes `value` as indented JSON to `path`; throws SessionError on failure.
void WriteJsonFile_(const std::filesystem::path& path, const json& value)
{
	std::ofstream file(path);
	file << value.dump(2) << '\n';
	if (!file) {
		ThrowCaptureSessionError(std::format("failed writing '{}'", path.string()), 1);
	}
}
} // namespace

void RunSnapshotCommand(const SnapshotCommandOptions& options, std::ostream& out)
{
	const std::string spec = ResolveRemoteControlEndpoint_();
	const std::unique_ptr<ipc::RemoteControlClient> client = ConnectRemoteControl_(spec);
	const BundleTarget_ target = PrepareBundle_(options.outName);

	// The recorder writes the composed image itself (named with the prefix); the client only reports where it landed.
	const std::string token = ipc::InspectSectionToken(ipc::InspectSection::SurfaceComposed);
	const json document = Request_(*client, MakeRequest_(target, ipc::RemoteCommand::Snapshot,
														 (uint32_t)ipc::InspectSection::SurfaceComposed, false));
	const json* captured = CapturedSection_(document, token);
	const json* file = captured ? Member_(*captured, "file") : nullptr;
	if (!file) {
		ThrowCaptureSessionError(std::format("snapshot unavailable: {}", UnavailableReason_(document, token)), 1);
	}
	out << std::format("snapshot written to {}\n", file->get<std::string>());
}

void RunDumpCommand(const DumpCommandOptions& options, std::ostream& out)
{
	// Checked before connecting so a bare `dump` fails with a usage error and no endpoint is needed.
	if (options.sections == 0 && !options.manifest) {
		ThrowCaptureSessionError("dump selects nothing: give at least one item flag (--composed, --swapchain, "
								 "--overlay-image, --ui-tree, --metrics, --manifest) or --all",
								 2);
	}
	const std::string spec = ResolveRemoteControlEndpoint_();
	const std::unique_ptr<ipc::RemoteControlClient> client = ConnectRemoteControl_(spec);
	const BundleTarget_ target = PrepareBundle_(options.outName);
	json document =
		Request_(*client, MakeRequest_(target, ipc::RemoteCommand::Dump, options.sections, options.bestEffort));

	json files = json::array();
	// Requested items that were not produced: the answer's unavailable list plus client-side failures.
	std::vector<std::string> missing;
	json clientFailures = json::array();
	for (const ipc::InspectSection section : insp::kInspectSections) {
		if ((options.sections & (uint32_t)section) == 0) {
			continue;
		}
		const std::string token = ipc::InspectSectionToken(section);
		if (section == ipc::InspectSection::UiTree) {
			const json* tree = Member_(document, "ui_tree");
			if (!tree || !tree->is_object()) {
				missing.push_back(token);
				continue;
			}
			json stamped = *tree;
			try {
				StampNodes_(stamped);
			} catch (const json::exception& e) {
				clientFailures.push_back(
					{{"section", token}, {"reason", std::format("malformed UI tree: {}", e.what())}});
				missing.push_back(token);
				continue;
			}
			WriteJsonFile_(target.dir / (target.prefix + "ui-tree.json"), stamped);
			files.push_back(target.prefix + "ui-tree.json");
		} else if (section == ipc::InspectSection::Metrics) {
			const json* metrics = Member_(document, "metrics");
			if (!metrics) {
				missing.push_back(token);
				continue;
			}
			WriteJsonFile_(target.dir / (target.prefix + "metrics.json"), *metrics);
			files.push_back(target.prefix + "metrics.json");
		} else {
			// Surface: the recorder wrote the PNG into dir; the answer names the file.
			const json* captured = CapturedSection_(document, token);
			const json* file = captured ? Member_(*captured, "file") : nullptr;
			if (!file) {
				missing.push_back(token);
				continue;
			}
			files.push_back(std::filesystem::path(file->get<std::string>()).filename().string());
		}
	}

	json inspection = document.value("inspection", json::object());
	json unavailable = inspection.value("unavailable", json::array());
	inspection.erase("unavailable");
	for (json& failure : clientFailures) {
		unavailable.push_back(std::move(failure));
	}
	if (options.manifest) {
		json manifest = document.value("manifest", json::object());
		manifest["inspection"] = std::move(inspection);
		manifest["partial_failures"] = unavailable;
		manifest["endpoint"] = spec;
		manifest["files"] = files;
		WriteJsonFile_(target.dir / (target.prefix + "manifest.json"), manifest);
	}

	out << std::format("dump written to {}: {}\n", (target.dir / target.prefix).string(), files.dump());
	for (const json& failure : unavailable) {
		out << std::format("unavailable {}: {}\n", failure.value("section", std::string{}),
						   failure.value("reason", std::string{}));
	}
	// Strict requests fail when something they asked for is missing; the files that were produced are already written.
	if (!options.bestEffort && !missing.empty()) {
		ThrowCaptureSessionError(std::format("dump incomplete: {} requested item(s) unavailable; the written files are "
											 "in '{}'",
											 missing.size(), target.dir.string()),
								 1);
	}
}
} // namespace pmon::lin::ses
