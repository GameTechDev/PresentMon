#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Install clang and lld of one LLVM release from apt.llvm.org (CI runners).
#
# The repository signing key is the file committed next to this script (keys/apt-llvm-org.asc). Before use it must hold
# exactly one primary key with the fingerprint below, and it is then the only key apt trusts for this repository. No
# remote script is run and no key is downloaded. If LLVM rotates its key, replace the file and the fingerprint together
# after reviewing the new key.
#
# usage: install-llvm.sh <llvm-major-version>
#        install-llvm.sh --check-key <key-file>     (verify a key file against the pinned fingerprint; no changes)
set -euo pipefail

LLVM_KEY_FINGERPRINT="6084F3CF814B57C1CF12EFD515CF4D18AF4F7421"
script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
committed_key="${script_dir}/keys/apt-llvm-org.asc"

verify_key() {
	local file="$1" primaries fingerprint
	primaries="$(gpg --show-keys --with-colons "${file}" | awk -F: '$1 == "pub" { n++ } END { print n + 0 }')"
	if [[ "${primaries}" -ne 1 ]]; then
		echo "install-llvm.sh: expected exactly one primary key in ${file}, found ${primaries}" >&2
		return 1
	fi
	fingerprint="$(gpg --show-keys --with-colons "${file}" | awk -F: '$1 == "pub" { p = 1; next } p && $1 == "fpr" { print $10; exit }')"
	if [[ "${fingerprint}" != "${LLVM_KEY_FINGERPRINT}" ]]; then
		echo "install-llvm.sh: key fingerprint ${fingerprint} in ${file} does not match the pinned ${LLVM_KEY_FINGERPRINT}" >&2
		return 1
	fi
}

if [[ $# -eq 2 && "$1" == "--check-key" ]]; then
	verify_key "$2"
	echo "install-llvm.sh: key file matches the pinned fingerprint"
	exit 0
fi

if [[ $# -ne 1 || ! "$1" =~ ^[0-9]+$ ]]; then
	echo "usage: install-llvm.sh <llvm-major-version> | --check-key <key-file>" >&2
	exit 2
fi
version="$1"

verify_key "${committed_key}"

# shellcheck disable=SC1091
. /etc/os-release
codename="${VERSION_CODENAME:?VERSION_CODENAME is not set in /etc/os-release}"

work_dir="$(mktemp -d)"
trap 'rm -rf -- "${work_dir}"' EXIT

gpg --dearmor <"${committed_key}" >"${work_dir}/llvm.gpg"
sudo install -D -m 0644 "${work_dir}/llvm.gpg" /usr/share/keyrings/apt-llvm-org.gpg
echo "deb [signed-by=/usr/share/keyrings/apt-llvm-org.gpg] https://apt.llvm.org/${codename}/ llvm-toolchain-${codename}-${version} main" |
	sudo tee /etc/apt/sources.list.d/apt-llvm-org.list >/dev/null

sudo apt-get update
sudo apt-get install -y --no-install-recommends "clang-${version}" "lld-${version}"
