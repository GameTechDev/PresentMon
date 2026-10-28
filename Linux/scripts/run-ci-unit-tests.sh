#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Run portable unit tests (Catch tag [ci]) from a CMake preset build tree.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
preset="clang-release"
build_dir="${repo_root}/build/${preset}"
junit_dir=""

while [[ $# -gt 0 ]]; do
	case "$1" in
	--preset)
		preset="$2"
		build_dir="${repo_root}/build/${preset}"
		shift 2
		;;
	--build-dir)
		build_dir="$2"
		if [[ "${build_dir}" != /* ]]; then
			build_dir="${repo_root}/${build_dir}"
		fi
		shift 2
		;;
	--junit-dir)
		junit_dir="$2"
		shift 2
		;;
	*)
		echo "run-ci-unit-tests.sh: unknown argument: $1" >&2
		exit 2
		;;
	esac
done

if [[ ! -d "${build_dir}" ]]; then
	echo "run-ci-unit-tests.sh: build directory not found: ${build_dir}" >&2
	exit 1
fi

# Catch --out is resolved from the test process cwd (we cd into build_dir).
if [[ -n "${junit_dir}" ]]; then
	if [[ "${junit_dir}" != /* ]]; then
		junit_dir="${repo_root}/${junit_dir}"
	fi
	mkdir -p "${junit_dir}"
fi

ci_tag='[ci]'
executables=(
	presentmon_isolated_workload_autokill_test
	presentmon_linux_unit_tests
	presentmon_isolated_session_report_writer_test
	presentmon_isolated_frame_csv_writer_test
	presentmon_isolated_telemetry_summary_csv_writer_test
	presentmon_isolated_stream_provider_bootstrap_test
)

summary_file="${GITHUB_STEP_SUMMARY:-}"
if [[ -n "${summary_file}" ]]; then
	{
		echo "## CI unit tests (Catch tag \`[ci]\`)"
		echo ""
		echo "Preset: \`${preset}\` | Build: \`${build_dir}\`"
		echo ""
		echo "| Executable | Result | JUnit |"
		echo "| --- | --- | --- |"
	} >>"${summary_file}"
fi

overall_exit=0
for name in "${executables[@]}"; do
	exe="${build_dir}/${name}"
	if [[ ! -x "${exe}" ]]; then
		echo "run-ci-unit-tests.sh: missing executable: ${exe}" >&2
		exit 1
	fi
	echo "run-ci-unit-tests.sh: ${name} ${ci_tag}"
	junit_path=""
	if [[ -n "${junit_dir}" ]]; then
		junit_path="${junit_dir}/${name}.xml"
	fi
	set +e
	(
		cd "${build_dir}"
		unit_env=()
		if [[ "${name}" == "presentmon_linux_unit_tests" ]]; then
			unit_env=(SteamAppId=730 SteamGameId=730)
		fi
		if [[ -n "${junit_path}" ]]; then
			env "${unit_env[@]}" "${exe}" "${ci_tag}" --reporter junit --out "${junit_path}"
		else
			env "${unit_env[@]}" "${exe}" "${ci_tag}" --reporter compact --success
		fi
	)
	step_exit=$?
	set -e
	result="pass"
	if [[ ${step_exit} -ne 0 ]]; then
		result="**fail**"
		overall_exit=1
	fi
	if [[ -n "${summary_file}" ]]; then
		junit_cell="-"
		if [[ -n "${junit_path}" && -f "${junit_path}" ]]; then
			junit_cell="\`${junit_path##*/}\`"
		fi
		echo "| \`${name}\` | ${result} | ${junit_cell} |" >>"${summary_file}"
	fi
done

if [[ -n "${summary_file}" ]]; then
	{
		echo ""
		if [[ ${overall_exit} -eq 0 ]]; then
			echo "All CI unit test executables passed."
		else
			echo "At least one CI unit test executable failed."
		fi
	} >>"${summary_file}"
fi

exit "${overall_exit}"
