#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Build and pack a release presentmon tarball (portable-release preset: glibc 2.35 baseline, static C++ runtime).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${repo_root}"

preset="portable-release"
build_dir="${repo_root}/build/${preset}"
dist_dir="${repo_root}/dist"
staging_root="${dist_dir}/staging"
history_file="${dist_dir}/deploy-history.json"

prerelease=""
beta_n=""
beta_release=0
allow_duplicate_beta=0
allow_downgrade_beta=0
dry_run=0
gpg_passphrase_file=""
encrypted_only=0

usage() {
	cat <<'EOF'
Usage: deploy-presentmon.sh [options]

Options:
  --beta-release              Auto beta.N+1 for current VERSION base
  --beta N                    Shorthand for --prerelease beta.N
  --prerelease SUFFIX         e.g. beta.2 (no leading hyphen)
  --allow-duplicate-beta      Allow same beta N as last deploy for this base
  --allow-downgrade-beta      Allow beta N lower than last deploy
  --gpg-passphrase-file PATH  After pack, AES256 symmetric .tar.gz.gpg (passphrase file mode 600)
  --encrypted-only            With --gpg-passphrase-file, remove plain .tar.gz after .gpg
  --dry-run                   Resolve version and beta checks only
  -h, --help                  Show help

Environment:
  PMON_DEPLOY_CXX             C++ compiler for the portable configure when the preset's unversioned clang++ is not
                              installed (for example clang++-21); passed as -DCMAKE_CXX_COMPILER on every deploy

Exit codes: 10 duplicate beta (mild), 11 downgrade beta (severe)
EOF
}

while [[ $# -gt 0 ]]; do
	case "$1" in
	--beta-release) beta_release=1; shift ;;
	--beta)
		shift
		beta_n="${1:?--beta requires N}"
		shift
		;;
	--prerelease)
		shift
		prerelease="${1:?--prerelease requires suffix}"
		shift
		;;
	--allow-duplicate-beta) allow_duplicate_beta=1; shift ;;
	--allow-downgrade-beta) allow_downgrade_beta=1; shift ;;
	--gpg-passphrase-file)
		shift
		gpg_passphrase_file="${1:?--gpg-passphrase-file requires PATH}"
		shift
		;;
	--encrypted-only) encrypted_only=1; shift ;;
	--dry-run) dry_run=1; shift ;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		echo "Unknown option: $1" >&2
		usage >&2
		exit 2
		;;
	esac
done

if [[ "${encrypted_only}" -eq 1 && -z "${gpg_passphrase_file}" ]]; then
	echo "deploy: --encrypted-only requires --gpg-passphrase-file" >&2
	exit 2
fi
if [[ -n "${gpg_passphrase_file}" ]]; then
	if [[ ! -f "${gpg_passphrase_file}" ]]; then
		echo "deploy: gpg passphrase file not found: ${gpg_passphrase_file}" >&2
		exit 2
	fi
	if ! command -v gpg >/dev/null 2>&1; then
		echo "deploy: gpg not found (required for --gpg-passphrase-file)" >&2
		exit 2
	fi
fi

base_version="$(tr -d ' \t\r\n' <"${repo_root}/VERSION")"
if [[ ! "${base_version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
	echo "deploy: invalid VERSION file: ${base_version}" >&2
	exit 2
fi

if [[ -n "${beta_n}" ]]; then
	prerelease="beta.${beta_n}"
fi

if [[ "${beta_release}" -eq 1 ]]; then
	if [[ -n "${prerelease}" && "${prerelease}" != beta.* ]]; then
		echo "deploy: --beta-release conflicts with explicit --prerelease" >&2
		exit 2
	fi
	last_n="$(python3 - "${history_file}" "${base_version}" <<'PY'
import json, sys
path, base = sys.argv[1], sys.argv[2]
try:
    with open(path) as f:
        data = json.load(f)
except FileNotFoundError:
    print(0)
    sys.exit(0)
entries = data if isinstance(data, list) else data.get("deployments", [])
best = 0
for e in entries:
    if e.get("baseVersion") != base:
        continue
    n = e.get("betaN")
    if isinstance(n, int) and n > best:
        best = n
print(best)
PY
)"
	beta_n=$((last_n + 1))
	prerelease="beta.${beta_n}"
fi

if [[ -n "${prerelease}" ]]; then
	full_version="${base_version}-${prerelease}"
	if [[ "${prerelease}" =~ ^beta\.([0-9]+)$ ]]; then
		beta_n="${BASH_REMATCH[1]}"
	fi
else
	full_version="${base_version}"
	beta_n=""
fi

if [[ -n "${beta_n}" ]]; then
	last_beta="$(python3 - "${history_file}" "${base_version}" <<'PY'
import json, sys
path, base = sys.argv[1], sys.argv[2]
try:
    with open(path) as f:
        data = json.load(f)
except FileNotFoundError:
    sys.exit(0)
entries = data if isinstance(data, list) else data.get("deployments", [])
best = 0
for e in entries:
    if e.get("baseVersion") != base:
        continue
    n = e.get("betaN")
    if isinstance(n, int) and n > best:
        best = n
print(best)
PY
)"
	if [[ "${last_beta}" -gt 0 ]]; then
		if [[ "${beta_n}" -lt "${last_beta}" ]]; then
			echo "deploy: SEVERE: beta.${beta_n} is lower than last beta.${last_beta} for base ${base_version}" >&2
			if [[ "${allow_downgrade_beta}" -eq 0 ]]; then
				exit 11
			fi
		elif [[ "${beta_n}" -eq "${last_beta}" ]]; then
			echo "deploy: WARNING: beta.${beta_n} matches last deployment for base ${base_version}" >&2
			if [[ "${allow_duplicate_beta}" -eq 0 ]]; then
				exit 10
			fi
		fi
	fi
fi

arch="$(uname -m)"
tarball_name="presentmon-${full_version}.tar.gz"
stage_dir="${staging_root}/presentmon-${full_version}"

echo "deploy: base=${base_version} full=${full_version} preset=${preset}"

if [[ "${dry_run}" -eq 1 ]]; then
	echo "deploy: dry-run OK (${tarball_name})"
	exit 0
fi

mkdir -p "${dist_dir}" "${staging_root}"
rm -rf "${stage_dir}"
mkdir -p "${stage_dir}/vklayer" "${stage_dir}/extras/telemetry"

echo "deploy: configuring ${preset} ..."
# The release always builds the tests, probe, and presentbench2 (the runtime check needs them), whatever an older cache says.
configure_args=(-DPMON_VERSION_PRERELEASE="${prerelease}" -DBUILD_TESTING=ON -DPMON_BUILD_PRESENTBENCH2=ON)
if [[ -n "${PMON_DEPLOY_CXX:-}" ]]; then
	configure_args+=(-DCMAKE_CXX_COMPILER="${PMON_DEPLOY_CXX}")
fi
cmake --preset "${preset}" "${configure_args[@]}" "${repo_root}"

# A preset configure after a compiler change discards the cache and still exits 0, so check the result before building.
cache_file="${build_dir}/CMakeCache.txt"
portable_problem=""
if [[ ! -f "${cache_file}" ]]; then
	portable_problem="no CMakeCache.txt"
elif ! grep -qx 'PMON_PORTABLE:BOOL=ON' "${cache_file}"; then
	portable_problem="PMON_PORTABLE is not ON"
elif ! grep -qE '^CMAKE_TOOLCHAIN_FILE:FILEPATH=.*/cmake/PmonPortableToolchain\.cmake$' "${cache_file}"; then
	portable_problem="CMAKE_TOOLCHAIN_FILE is not cmake/PmonPortableToolchain.cmake"
elif ! grep -qE '^CMAKE_CXX_FLAGS:STRING=.*--gcc-install-dir=' "${cache_file}"; then
	portable_problem="CMAKE_CXX_FLAGS lacks --gcc-install-dir"
elif ! grep -qE '^PMON_SYSROOT_CACHE_DIR:PATH=.+$' "${cache_file}"; then
	portable_problem="PMON_SYSROOT_CACHE_DIR is not recorded"
fi
if [[ -n "${portable_problem}" ]]; then
	echo "deploy: ${build_dir} is not a portable configuration (${portable_problem}); nothing was built. Delete it and run deploy again (set PMON_DEPLOY_CXX to select a versioned clang++; a compiler other than the cached one makes CMake discard the cache)" >&2
	rm -rf -- "${stage_dir}"
	exit 1
fi
# The sysroot cache directory the build tree recorded on its first configure (never the calling environment's).
sysroot_cache_dir="$(sed -n 's/^PMON_SYSROOT_CACHE_DIR:PATH=//p' "${cache_file}" | head -n 1)"

echo "deploy: building ..."
PMON_BUILD_DIR="${build_dir}" "${repo_root}/scripts/build-product.sh"

presentmon_bin="${build_dir}/presentmon"
presentbench2_bin="${build_dir}/presentbench2"
vklayer_dir="${build_dir}/vklayer"
for f in "${presentmon_bin}" "${presentbench2_bin}" "${vklayer_dir}/libpmon_vulkan_layer.so" "${vklayer_dir}/VkLayer_PresentMon.json"; do
	if [[ ! -e "${f}" ]]; then
		echo "deploy: missing build artifact: ${f}" >&2
		exit 1
	fi
done

install -m755 "${presentmon_bin}" "${stage_dir}/presentmon"
install -m755 "${presentbench2_bin}" "${stage_dir}/presentbench2"
install -m755 "${vklayer_dir}/libpmon_vulkan_layer.so" "${stage_dir}/vklayer/"
install -m644 "${vklayer_dir}/VkLayer_PresentMon.json" "${stage_dir}/vklayer/"
install -m644 "${repo_root}/docs/QUICKSTART.md" "${stage_dir}/QUICKSTART.md"
install -m644 "${repo_root}/docs/USER_GUIDE.md" "${stage_dir}/USER_GUIDE.md"
install -m755 "${repo_root}/scripts/package/install.sh" "${stage_dir}/install.sh"
install -m755 "${repo_root}/scripts/package/uninstall.sh" "${stage_dir}/uninstall.sh"
install -m755 "${repo_root}/scripts/install-powercap-rapl-permissions.sh" "${stage_dir}/extras/telemetry/install-powercap-rapl-permissions.sh"
install -m644 "${repo_root}/scripts/udev/99-powercap-intel-rapl.rules" "${stage_dir}/extras/telemetry/99-powercap-intel-rapl.rules"
install -dm755 "${stage_dir}/extras/hotkey"
install -m755 "${repo_root}/scripts/install-input-group-permissions.sh" "${stage_dir}/extras/hotkey/install-input-group-permissions.sh"

# Portable release gates run on the staged files, before any tarball or dist/ change.
deploy_fail_staged() {
	echo "deploy: $1; nothing was packed (staging removed)" >&2
	rm -rf -- "${stage_dir}"
	exit 1
}

echo "deploy: checking glibc compatibility of staged files ..."
if ! python3 "${repo_root}/scripts/portable/check-glibc-compat.py" --recursive "${stage_dir}"; then
	deploy_fail_staged "glibc compatibility gate failed"
fi

echo "deploy: running old-glibc runtime check ..."
sysroot_root="$(python3 "${repo_root}/scripts/portable/sysroot.py" path --cache-dir "${sysroot_cache_dir}")" || deploy_fail_staged "sysroot setup failed"
if ! python3 "${repo_root}/scripts/portable/run-old-glibc-runtime-test.py" \
	--sysroot "${sysroot_root}" \
	--presentmon "${stage_dir}/presentmon" \
	--presentbench2 "${stage_dir}/presentbench2" \
	--layer "${stage_dir}/vklayer/libpmon_vulkan_layer.so" \
	--probe "${build_dir}/pmon_layer_probe" \
	--tests-dir "${build_dir}"; then
	deploy_fail_staged "old-glibc runtime check failed"
fi

version_text="$("${stage_dir}/presentmon" --version)"
version_out="${stage_dir}/.version-output.txt"
printf '%s' "${version_text}" >"${version_out}"

min_glibc="$(python3 "${repo_root}/scripts/portable/sysroot.py" info glibc-baseline)"
sysroot_digest="$(python3 "${repo_root}/scripts/portable/sysroot.py" info digest)"

# The installer's glibc baseline: one line MAJOR.MINOR. Written before manifest.txt and SHA256SUMS list the package.
printf '%s\n' "${min_glibc}" >"${stage_dir}/MIN_GLIBC"
chmod 644 "${stage_dir}/MIN_GLIBC"

python3 - "${stage_dir}/BUILD_INFO.json" "${version_out}" "${base_version}" "${full_version}" "${prerelease}" "${beta_n}" "${preset}" "${arch}" "${tarball_name}" "${min_glibc}" "${sysroot_digest}" <<'PY'
import json, re, sys
out_path, version_path = sys.argv[1], sys.argv[2]
base, full, prerelease, beta_n_s, preset, arch, tarball = sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], sys.argv[7], sys.argv[8], sys.argv[9]
min_glibc, sysroot_digest = sys.argv[10], sys.argv[11]
text = open(version_path).read()
git_m = re.search(r"^commit: (\S+)", text, re.M)
built_m = re.search(r"^built: (\S+)", text, re.M)
beta_n = int(beta_n_s) if beta_n_s.isdigit() else None
info = {
    "product": "presentmon",
    "baseVersion": base,
    "prerelease": prerelease or None,
    "betaN": beta_n,
    "fullVersion": full,
    "gitSha": git_m.group(1) if git_m else "unknown",
    "buildTimestampUtc": built_m.group(1) if built_m else "",
    "buildPreset": preset,
    "arch": arch,
    "tarball": tarball,
    "minGlibc": min_glibc,
    "sysrootManifestSha256": sysroot_digest,
    "versionOutput": text,
}
with open(out_path, "w") as f:
    json.dump(info, f, indent=2)
    f.write("\n")
PY

git_sha="$(python3 -c "import json; print(json.load(open('${stage_dir}/BUILD_INFO.json'))['gitSha'])")"
built_utc="$(python3 -c "import json; print(json.load(open('${stage_dir}/BUILD_INFO.json'))['buildTimestampUtc'])")"

rm -f "${version_out}"

(
	cd "${stage_dir}"
	find . -type f ! -name 'manifest.txt' ! -name 'SHA256SUMS' ! -name '.version-output.txt' -print0 |
		sort -z | while IFS= read -r -d '' rel; do
			rel="${rel#./}"
			size="$(stat -c '%s' "${rel}")"
			mode="$(stat -c '%a' "${rel}")"
			printf '%s %s %s\n' "${rel}" "${size}" "${mode}"
		done >manifest.txt
	sha256sum $(find . -type f ! -name 'SHA256SUMS' -printf '%P\n' | sort) >SHA256SUMS
)

# Drop prior release artifacts so dist/ holds at most the current plain/encrypted pair.
shopt -s nullglob
for old in \
	"${dist_dir}"/presentmon-*.tar.gz \
	"${dist_dir}"/presentmon-*.tar.gz.gpg \
	"${dist_dir}"/presentmon-*.tar.gz.enc; do
	rm -f "${old}"
done
shopt -u nullglob

tarball_path="${dist_dir}/${tarball_name}"
tar -czf "${tarball_path}" -C "${staging_root}" "presentmon-${full_version}"

if [[ -n "${gpg_passphrase_file}" ]]; then
	gpg_path="${tarball_path}.gpg"
	gpg --batch --yes --symmetric --cipher-algo AES256 \
		--passphrase-file "${gpg_passphrase_file}" \
		--output "${gpg_path}" "${tarball_path}"
	if [[ "${encrypted_only}" -eq 1 ]]; then
		rm -f "${tarball_path}"
		echo "deploy: encrypted-only ${gpg_path}"
	else
		echo "deploy: encrypted ${gpg_path}"
	fi
fi

artifact_path="${tarball_path}"
if [[ -n "${gpg_passphrase_file}" && "${encrypted_only}" -eq 1 ]]; then
	artifact_path="${gpg_path}"
fi

python3 - "${history_file}" <<PY
import json, os
path = "${history_file}"
record = {
    "fullVersion": "${full_version}",
    "baseVersion": "${base_version}",
    "prerelease": "${prerelease}" or None,
    "betaN": int("${beta_n}") if "${beta_n}".isdigit() else None,
    "gitSha": "${git_sha}",
    "buildTimestampUtc": "${built_utc}",
    "tarball": os.path.abspath("${artifact_path}"),
    "arch": "${arch}",
}
entries = []
if os.path.isfile(path):
    with open(path) as f:
        data = json.load(f)
    entries = data if isinstance(data, list) else data.get("deployments", [])
entries.append(record)
with open(path, "w") as f:
    json.dump({"deployments": entries}, f, indent=2)
    f.write("\n")
PY

if [[ -n "${gpg_passphrase_file}" && "${encrypted_only}" -eq 1 ]]; then
	echo "deploy: OK ${gpg_path}"
else
	echo "deploy: OK ${tarball_path}"
fi
echo "${version_text}"
