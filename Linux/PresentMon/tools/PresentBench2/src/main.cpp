// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/App.h>
#include <PresentBench2/Capabilities.h>
#include <PresentBench2/CliOptions.h>

#include <CommonUtilities/log/SpdlogConsole.h>

#include <cstdio>
#include <iostream>
#include <memory>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

namespace pb2 = pmon::lin::pb2;
namespace util = pmon::lin::util;

int main(int argc, char** argv)
{
	util::log::InitSpdlogConsole();

	if (auto code = pb2::cli::Options::Init(argc, argv, true)) {
		std::cerr << pb2::cli::Options::GetDiagnostics();
		return *code;
	}

	pb2::BenchConfig config;
	try {
		config = pb2::cli::Options::Get().ToConfig();
	} catch (const std::exception& ex) {
		std::cerr << "error: " << ex.what() << "\n";
		return 1;
	}

	if (!config.logPath.empty()) {
		try {
			auto fileSink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(config.logPath, true);
			auto logger = std::make_shared<spdlog::logger>("presentbench2", fileSink);
			spdlog::set_default_logger(logger);
		} catch (const std::exception& ex) {
			std::cerr << "error: failed to open log file: " << ex.what() << "\n";
			return 2;
		}
	}

	try {
		if (config.describeCapabilities) {
			const auto json = pb2::CapabilitiesToJson(pb2::ProbeCapabilities(config));
			std::fwrite(json.data(), 1, json.size(), stdout);
			std::fputc('\n', stdout);
			return 0;
		}
		pb2::App app(std::move(config));
		return app.Run();
	} catch (const std::exception& ex) {
		spdlog::error("{}", ex.what());
		std::cerr << "error: " << ex.what() << "\n";
		return 2;
	}
}
