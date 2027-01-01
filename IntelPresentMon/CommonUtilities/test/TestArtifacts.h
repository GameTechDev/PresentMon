// Copyright (C) 2027 Intel Corporation
// SPDX-License-Identifier: MIT
#pragma once

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <process.h>
#include <stdlib.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pmon::test::artifacts
{
    inline std::string ReadEnvironmentVariable(const char* name)
    {
        char* value = nullptr;
        size_t length = 0;
        if (_dupenv_s(&value, &length, name) != 0 || !value)
            return {};

        std::string result{ value };
        std::free(value);
        return result;
    }

    inline std::string SanitizePathComponent(std::string value)
    {
        for (auto& ch : value)
        {
            const auto c = static_cast<unsigned char>(ch);
            if (!std::isalnum(c) && ch != '-' && ch != '_' && ch != '.')
                ch = '_';
        }

        if (value.empty() || value == "." || value == "..")
            return "unspecified";

        return value;
    }

    inline std::string ReadRunIdFromFile(const std::string& path)
    {
        if (path.empty())
            return {};

        std::ifstream input{ path };
        std::string value;
        if (input && std::getline(input, value))
            return value;

        return {};
    }

    inline std::string ReadRunDirectoryFromFile(const std::string& path)
    {
        if (path.empty())
            return {};

        std::ifstream input{ path };
        std::string line;
        if (!input || !std::getline(input, line))
            return {};

        while (std::getline(input, line))
        {
            constexpr std::string_view prefix = "run_directory=";
            if (line.starts_with(prefix))
            {
                auto component = line.substr(prefix.size());
                if (component.empty() || component == "." || component == "..")
                    return {};
                if (component.find_first_of("/\\") != std::string::npos)
                    return {};
                return SanitizePathComponent(std::move(component));
            }
        }

        return {};
    }

    inline const std::string& RunId()
    {
        static const std::string value = []
        {
            auto runId = ReadEnvironmentVariable("PMON_TEST_RUN_ID");
            if (runId.empty())
                runId = ReadRunIdFromFile(ReadEnvironmentVariable("PMON_TEST_RUN_ID_FILE"));

            // GitHub Actions provides one stable identifier to all CTest child
            // processes in a workflow attempt, allowing their case folders to
            // share a run root without sharing per-case output.
            if (runId.empty())
            {
                const auto workflowRun = ReadEnvironmentVariable("GITHUB_RUN_ID");
                if (!workflowRun.empty())
                {
                    runId = "github-" + workflowRun;
                    const auto attempt = ReadEnvironmentVariable("GITHUB_RUN_ATTEMPT");
                    if (!attempt.empty())
                        runId += "-attempt-" + attempt;
                }
            }

            // Standalone IDE and VSTest runs remain isolated even when no
            // orchestration script supplies a run identifier.
            if (runId.empty())
            {
                const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
                runId = "local-" + std::to_string(_getpid()) + "-" + std::to_string(ticks);
            }

            return SanitizePathComponent(std::move(runId));
        }();

        return value;
    }

    inline const std::string& CaseId()
    {
        static const std::string value = []
        {
            auto caseId = ReadEnvironmentVariable("PMON_TEST_CASE_ID");
            if (caseId.empty())
                caseId = "pid-" + std::to_string(_getpid());
            return SanitizePathComponent(std::move(caseId));
        }();

        return value;
    }

    inline std::filesystem::path RunDirectory()
    {
        const auto runIdFile = ReadEnvironmentVariable("PMON_TEST_RUN_ID_FILE");
        const auto runDirectory = ReadRunDirectoryFromFile(runIdFile);
        if (!runDirectory.empty())
            return std::filesystem::path{ "TestRuns" } / runDirectory;

        // Coordinated runs with an explicit ID use a unique directory. CTest
        // uses the run-ID file above so its fixture can rotate current/.prev
        // exactly once before the isolated test processes start.
        if (!runIdFile.empty() ||
            !ReadEnvironmentVariable("PMON_TEST_RUN_ID").empty() ||
            !ReadEnvironmentVariable("GITHUB_RUN_ID").empty())
            return std::filesystem::path{ "TestRuns" } / RunId();

        // A standalone IDE/VSTest session has no coordinator. Rotate once per
        // test-host process, retain one previous run, and never let a cleanup
        // failure discard the current session's diagnostics.
        static const std::filesystem::path standaloneDirectory = []
        {
            const std::filesystem::path root{ "TestRuns" };
            const std::filesystem::path current = root / "current";
            const std::filesystem::path previous = root / ".prev";
            std::vector<std::string> warnings;
            std::error_code ec;

            std::filesystem::create_directories(root, ec);
            if (ec)
            {
                warnings.push_back("Could not create test artifact root: " + ec.message());
                return root / RunId();
            }

            ec.clear();
            if (std::filesystem::exists(previous, ec) && !ec)
            {
                std::filesystem::remove_all(previous, ec);
                if (ec)
                    warnings.push_back("Could not remove previous artifact backup: " + ec.message());
            }
            else if (ec)
            {
                warnings.push_back("Could not inspect previous artifact backup: " + ec.message());
            }

            bool rotated = true;
            ec.clear();
            if (std::filesystem::exists(current, ec) && !ec)
            {
                std::filesystem::rename(current, previous, ec);
                if (ec)
                {
                    rotated = false;
                    warnings.push_back("Could not rotate current artifacts: " + ec.message());
                }
            }
            else if (ec)
            {
                rotated = false;
                warnings.push_back("Could not inspect current artifacts: " + ec.message());
            }

            std::filesystem::path selected = rotated ? current : root / RunId();
            ec.clear();
            std::filesystem::create_directories(selected, ec);
            if (ec && rotated)
            {
                warnings.push_back("Could not create current artifact directory: " + ec.message());
                selected = root / RunId();
                ec.clear();
                std::filesystem::create_directories(selected, ec);
            }

            if (!warnings.empty())
            {
                std::ofstream warningFile{ selected / "rotation-warnings.txt", std::ios::app };
                for (const auto& warning : warnings)
                {
                    warningFile << warning << '\n';
                }
            }

            return selected;
        }();

        return standaloneDirectory;
    }

    inline std::filesystem::path CaseDirectory()
    {
        return RunDirectory() / "cases" / CaseId();
    }

    inline std::string GetCaseFolder(std::string_view category, std::string_view suite)
    {
        return (CaseDirectory() / std::string(category) / std::string(suite)).string();
    }

    inline std::string GetRunOutputFolder(std::string_view name)
    {
        return (RunDirectory() / "TestOutput" / std::string(name)).string();
    }

    inline std::string GetRunLogFolder(std::string_view name)
    {
        return (RunDirectory() / "TestLogs" / std::string(name)).string();
    }
}
