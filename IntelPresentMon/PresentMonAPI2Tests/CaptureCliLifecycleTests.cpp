// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT
#include "../CommonUtilities/win/WinAPI.h"
#include "CppUnitTest.h"
#include "Folders.h"
#include "TestProcess.h"
#include "../CommonUtilities/test/MachineExpectations.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace std::literals;

namespace CaptureCliLifecycleTests
{
	namespace machine = pmon::util::test;
	namespace fs = std::filesystem;

	class TestFixture : public CommonTestFixture
	{
	protected:
		const CommonProcessArgs& GetCommonArgs() const override
		{
			static CommonProcessArgs args{
				.ctrlPipe = R"(\\.\pipe\pm-capture-cli-lifecycle-ctrl)",
				.shmNamePrefix = "pm_capture_cli_lifecycle",
				.logLevel = "info",
				.logFolder = logFolder_,
				.suppressService = false,
			};
			return args;
		}
	};

	static bool FileContains_(const fs::path& path, const std::string& text)
	{
		std::ifstream file{ path };
		const std::string contents{ std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} };
		return contents.find(text) != std::string::npos;
	}

	static bool ClientLogContains_(const fs::path& folder, const std::string& text)
	{
		std::error_code ec;
		for (const auto& entry : fs::directory_iterator{ folder, ec }) {
			const auto name = entry.path().filename().string();
			if (name.starts_with("pmlog-client-") && name.ends_with(".txt") &&
				FileContains_(entry.path(), text)) {
				return true;
			}
		}
		return false;
	}

	template<typename F>
	static bool WaitFor_(std::chrono::milliseconds timeout, F&& predicate)
	{
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		do {
			if (predicate()) {
				return true;
			}
			std::this_thread::sleep_for(25ms);
		} while (std::chrono::steady_clock::now() < deadline);
		return predicate();
	}

	static std::vector<std::string> MakeCaptureArgs_(std::vector<std::string> extras = {})
	{
		std::vector<std::string> args{
			"--log-synchronous"s,
			"capture"s,
		};
		args.append_range(std::move(extras));
		return args;
	}

	static void EnsureOutFolder_()
	{
		std::error_code ec;
		fs::create_directories(outFolder_, ec);
		Assert::IsFalse((bool)ec, L"failed to create CaptureCliLifecycle output folder");
	}

	static fs::path MakeOutCsvPath_(std::string_view stem)
	{
		EnsureOutFolder_();
		return fs::absolute(fs::path{ outFolder_ } / std::format("{}.csv", stem));
	}

	static std::set<fs::path> ListPmcapFilesInCwd_()
	{
		std::set<fs::path> files;
		std::error_code ec;
		for (const auto& entry : fs::directory_iterator{ ".", ec }) {
			if (!entry.is_regular_file()) {
				continue;
			}
			const auto name = entry.path().filename().string();
			if (name.starts_with("pmcap-") && name.ends_with(".csv")) {
				files.insert(fs::absolute(entry.path()));
			}
		}
		return files;
	}

	// A capture only proves something if it recorded frames: the header row alone is not enough.
	static bool CsvHasFrameRow_(const fs::path& path)
	{
		std::ifstream file{ path };
		std::string header;
		if (!std::getline(file, header) || !header.starts_with("Application,")) {
			return false;
		}
		const auto separators = std::count(header.begin(), header.end(), ',');
		for (std::string row; std::getline(file, row);) {
			// a complete frame row has one field per header column
			if (!row.empty() && std::count(row.begin(), row.end(), ',') == separators) {
				return true;
			}
		}
		return false;
	}

	static bool WaitForFrameRow_(const fs::path& path)
	{
		return WaitFor_(machine::ScaleWait(10s), [&] {
			return CsvHasFrameRow_(path);
		});
	}

	TEST_CLASS(CaptureCliLifecycleTests)
	{
	public:
		TEST_METHOD_INITIALIZE(SetUp)
		{
			fixture_.Setup();
		}
		TEST_METHOD_CLEANUP(TearDown)
		{
			fixture_.Cleanup();
		}

		TEST_METHOD(DefaultOutputWritesTimestampedCsvInCwd)
		{
			const auto before = ListPmcapFilesInCwd_();
			auto presenter = fixture_.LaunchPresenter();
			auto kernel = fixture_.LaunchKernel(MakeCaptureArgs_({
				"--target-pid"s, std::to_string(presenter.GetId()),
				"--duration"s, "1"s,
			}));
			Assert::IsTrue(kernel.WaitForExit(machine::ScaleWait(20s)),
				L"default-output capture should finish after duration");
			Assert::AreEqual(0, kernel.GetExitCode());

			fs::path created;
			Assert::IsTrue(WaitFor_(machine::ScaleWait(5s), [&] {
				const auto after = ListPmcapFilesInCwd_();
				for (const auto& path : after) {
					if (!before.contains(path)) {
						created = path;
						return true;
					}
				}
				return false;
			}), L"omitted --output should create a pmcap-*.csv in the working directory");

			Assert::IsTrue(created.filename().string().starts_with("pmcap-"),
				L"default capture filename should use the pmcap- prefix");
			Assert::IsTrue(CsvHasFrameRow_(created), L"default capture CSV should contain frame rows");
			std::error_code ec;
			fs::remove(created, ec);
		}

		TEST_METHOD(UserStopViaStdinStopsCaptureGracefully)
		{
			const auto outCsv = MakeOutCsvPath_("user-stop");
			std::error_code ec;
			fs::remove(outCsv, ec);

			auto presenter = fixture_.LaunchPresenter();
			auto kernel = fixture_.LaunchKernel(MakeCaptureArgs_({
				"--target-pid"s, std::to_string(presenter.GetId()),
				"--duration"s, "30"s,
				"--output"s, outCsv.string(),
			}));
			Assert::IsTrue(WaitFor_(machine::ScaleWait(10s), [&] {
				return ClientLogContains_(logFolder_, "Capture set to true");
			}), L"capture should be armed before user stop");
			Assert::IsTrue(WaitFor_(machine::ScaleWait(5s), [&] {
				return fs::exists(outCsv);
			}), L"output CSV should exist once capture is armed");
			Assert::IsTrue(WaitForFrameRow_(outCsv), L"capture should record frames before user stop");

			kernel.WriteStdin("%q\n");
			Assert::IsTrue(kernel.WaitForExit(machine::ScaleWait(15s)),
				L"user stop should end capture promptly");
			Assert::AreEqual(0, kernel.GetExitCode());
			Assert::IsTrue(fs::exists(outCsv), L"user-stop capture should leave an output CSV");
			Assert::IsTrue(CsvHasFrameRow_(outCsv), L"user-stop capture CSV should contain frame rows");
			fs::remove(outCsv, ec);
		}

		TEST_METHOD(TargetExitFinishesCaptureGracefully)
		{
			const auto outCsv = MakeOutCsvPath_("target-exit");
			std::error_code ec;
			fs::remove(outCsv, ec);

			auto presenter = fixture_.LaunchPresenter();
			auto kernel = fixture_.LaunchKernel(MakeCaptureArgs_({
				"--target-pid"s, std::to_string(presenter.GetId()),
				"--duration"s, "30"s,
				"--output"s, outCsv.string(),
			}));
			Assert::IsTrue(WaitFor_(machine::ScaleWait(10s), [&] {
				return ClientLogContains_(logFolder_, "Capture set to true");
			}), L"capture should be armed before target exit");
			Assert::IsTrue(WaitFor_(machine::ScaleWait(5s), [&] {
				return fs::exists(outCsv);
			}), L"output CSV should exist once capture is armed");
			Assert::IsTrue(WaitForFrameRow_(outCsv), L"capture should record frames before target exit");

			presenter.Murder();
			Assert::IsTrue(kernel.WaitForExit(machine::ScaleWait(15s)),
				L"target exit should finish capture without waiting for full duration");
			Assert::AreEqual(0, kernel.GetExitCode());
			Assert::IsTrue(fs::exists(outCsv), L"target-exit capture should leave an output CSV");
			Assert::IsTrue(CsvHasFrameRow_(outCsv), L"target-exit capture CSV should contain frame rows");
			fs::remove(outCsv, ec);
		}

		TEST_METHOD(StaleTargetReturnsFailure)
		{
			auto presenter = fixture_.LaunchPresenter();
			const auto stalePid = presenter.GetId();
			presenter.Murder();

			auto kernel = fixture_.LaunchKernel(MakeCaptureArgs_({
				"--target-pid"s, std::to_string(stalePid),
				"--duration"s, "30"s,
			}));
			Assert::IsTrue(kernel.WaitForExit(machine::ScaleWait(15s)),
				L"stale target should terminate capture promptly");
			Assert::IsTrue(kernel.GetExitCode() != 0,
				L"stale target should return a failure exit code");
		}

	private:
		TestFixture fixture_;
	};
}
