#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Maintainer-only: regenerate scripts/portable/sysroot.manifest from a snapshot timestamp.
#
# Runs unprivileged. Dependency resolution uses a private apt state tree under mktemp (empty dpkg status, private
# lists and cache), so no host apt state is read or written. Consumers never run this script.
#
# SHA-256 values are taken from the snapshot Packages index entry for each file (apt --print-uris on some apt builds
# prints only MD5 digests). Pool filenames drop the epoch, so matching strips it from the version.
#
# Overlays pin one extra package each and take only the listed file from it; they are resolved by exact
# package name from the same snapshot indexes (exactly one version) and are not part of the apt closure.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

snapshot="20261201T000000Z"
output="${here}/sysroot.manifest"
glibc_baseline="2.35"
gcc_version="15.2"
top_level="libc6 libc6-dev linux-libc-dev libstdc++-15-dev libgcc-15-dev gcc-15-base libvulkan1 libvulkan-dev libwayland-client0 libwayland-dev wayland-protocols libxcb1 libxcb1-dev"
# Cut points: packages removed from the closure after resolution, with the reason each is cut. Their subtrees are
# never followed (sysroot_closure.minimal_closure). GCC runtimes come from the host toolchain or are not linked.
#   gcc-16-base libasan8 libatomic1 libgcc-s1 libgomp1 libhwasan0 libitm1 liblsan0 libquadmath0 libstdc++6 libtsan2
#   libubsan1   GCC runtimes (the static libstdc++/libgcc are supplied by gcc-15 packages; no libgcc_s in the sysroot)
#   libcrypt1 libcrypt-dev  not linked or loaded by the portable outputs
#   libc-dev-bin            programs (ldconfig, getent), not needed to link
#   libnsl-dev libtirpc-dev rpcsvc-proto  RPC headers and libraries not used; rpc/netdb.h comes from libc6-dev
#   python3                 libvulkan-dev dependency only; the build does not run Python from the sysroot
#   libwayland-bin          host supplies wayland-scanner
#   libwayland-cursor0 libwayland-egl1 libwayland-server0  not used by the portable outputs
#   xorg-sgml-doctools      documentation tooling
exclude="gcc-16-base libasan8 libatomic1 libgcc-s1 libgomp1 libhwasan0 libitm1 liblsan0 libquadmath0 libstdc++6 libtsan2 libubsan1 libcrypt1 libcrypt-dev libc-dev-bin libnsl-dev libtirpc-dev rpcsvc-proto python3 libwayland-bin libwayland-cursor0 libwayland-egl1 libwayland-server0 xorg-sgml-doctools"
default_overlay="linux-hwe-6.8-headers-6.8.0-149:usr/src/linux-hwe-6.8-headers-6.8.0-149/include/uapi/drm/xe_drm.h:usr/include/drm/xe_drm.h"
overlays=()

usage() {
	cat <<'EOF'
Usage: regenerate-sysroot-manifest.sh [options]

  --snapshot TS         snapshot timestamp (default 20261201T000000Z)
  --output PATH         manifest path (default scripts/portable/sysroot.manifest)
  --top-level "PKGS"    space separated top-level apt packages (default: the pinned list)
  --exclude "PKGS"      packages removed from the closure after resolution
  --overlay PKG:SRC:DEST
                        take the regular file SRC from the exact package PKG into the sysroot at DEST (repeatable;
                        DEST must be under usr/include/). Default: the drm/xe_drm.h overlay (linux-hwe-6.8 headers).
  -h, --help            show this help
EOF
}

while [[ $# -gt 0 ]]; do
	case "$1" in
	--snapshot) snapshot="${2:?--snapshot requires TS}"; shift 2 ;;
	--output) output="${2:?--output requires PATH}"; shift 2 ;;
	--top-level) top_level="${2:?--top-level requires PKGS}"; shift 2 ;;
	--exclude) exclude="${2:?--exclude requires PKGS}"; shift 2 ;;
	--overlay) overlays+=("${2:?--overlay requires PKG:SRC:DEST}"); shift 2 ;;
	-h | --help) usage; exit 0 ;;
	*) echo "regenerate-sysroot-manifest: unknown argument: $1" >&2; usage >&2; exit 2 ;;
	esac
done

if [[ ${#overlays[@]} -eq 0 ]]; then
	overlays=("${default_overlay}")
fi

for tool in apt-get python3; do
	if ! command -v "${tool}" >/dev/null 2>&1; then
		echo "regenerate-sysroot-manifest: required tool '${tool}' not found" >&2
		exit 1
	fi
done

work="$(mktemp -d "${TMPDIR:-/tmp}/pmon-sysroot-regen.XXXXXX")"
cleanup() {
	rm -rf -- "${work}"
}
trap cleanup EXIT

apt_dir="${work}/apt"
mkdir -p "${apt_dir}/state/lists/partial" "${apt_dir}/cache/archives/partial" "${apt_dir}/etc/apt/apt.conf.d" \
	"${apt_dir}/etc/apt/preferences.d" "${apt_dir}/etc/apt/sources.list.d" "${apt_dir}/log"
: >"${apt_dir}/status"

# Indexes are authenticated against pinned keys (keys/): the Ubuntu archive signing key
# F6ECB3762474EDA9D21B7022871920D1991BC93C and the ubuntu-toolchain-r/test PPA signing key
# C8EC952E2A0E1FBDC5090F6A2C277A0A352154E5. The SHA-256 values taken from these indexes become the manifest that every
# portable build trusts, so an index that fails verification is fatal.
ubuntu_key="${here}/keys/ubuntu-archive.asc"
ppa_key="${here}/keys/ubuntu-toolchain-r-test-ppa.asc"
for key in "${ubuntu_key}" "${ppa_key}"; do
	if [[ ! -s "${key}" ]]; then
		echo "regenerate-sysroot-manifest: pinned signing key ${key} is missing" >&2
		exit 1
	fi
done

cat >"${apt_dir}/sources.list" <<EOF
deb [signed-by=${ubuntu_key} arch=amd64] https://snapshot.ubuntu.com/ubuntu/${snapshot} jammy main universe
deb [signed-by=${ubuntu_key} arch=amd64] https://snapshot.ubuntu.com/ubuntu/${snapshot} jammy-updates main universe
deb [signed-by=${ppa_key} arch=amd64] https://snapshot.ppa.launchpadcontent.net/ubuntu-toolchain-r/test/ubuntu/${snapshot} jammy main
EOF

cat >"${apt_dir}/apt.conf" <<EOF
Dir::State "${apt_dir}/state";
Dir::State::status "${apt_dir}/status";
Dir::Cache "${apt_dir}/cache";
Dir::Etc "${apt_dir}/etc/apt";
Dir::Etc::sourcelist "${apt_dir}/sources.list";
Dir::Etc::sourceparts "${apt_dir}/etc/apt/sources.list.d";
Dir::Etc::preferences "${apt_dir}/etc/apt/preferences.d";
Dir::Log "${apt_dir}/log";
APT::Architecture "amd64";
APT::Architectures { "amd64"; };
Acquire::Languages "none";
EOF

export APT_CONFIG="${apt_dir}/apt.conf"
echo "regenerate: apt-get update (snapshot ${snapshot})" >&2
apt-get update >"${work}/update.log" 2>&1 || {
	cat "${work}/update.log" >&2
	echo "regenerate-sysroot-manifest: apt-get update failed" >&2
	exit 1
}
# Fail closed: a rejected or unsigned index must never reach the manifest, whatever the apt exit status was.
if grep -qiE 'GPG error|NO_PUBKEY|not signed|BADSIG|EXPKEYSIG|is not valid yet|has expired' "${work}/update.log"; then
	cat "${work}/update.log" >&2
	echo "regenerate-sysroot-manifest: index signature verification failed" >&2
	exit 1
fi

echo "regenerate: resolving closure" >&2
# shellcheck disable=SC2086
apt-get install --print-uris -y --no-install-recommends ${top_level} >"${work}/uris.txt" 2>"${work}/uris.err" || {
	cat "${work}/uris.err" >&2
	echo "regenerate-sysroot-manifest: dependency resolution failed" >&2
	exit 1
}

python3 - "${here}" "${work}/uris.txt" "${apt_dir}/state/lists" "${snapshot}" "${glibc_baseline}" "${gcc_version}" \
	"${top_level}" "${exclude}" "${output}" "${overlays[@]}" <<'PY'
import glob
import hashlib
import os
import re
import sys
import urllib.parse

helper_dir, uris_path, lists_dir, snapshot, baseline, gcc, top_level, exclude, output = sys.argv[1:10]
overlay_specs = sys.argv[10:]
sys.path.insert(0, helper_dir)
import sysroot_closure  # noqa: E402

excluded = set(exclude.split())
top = top_level.split()

for name in top:
    if name in excluded:
        sys.exit(f"regenerate-sysroot-manifest: top-level package {name} is also excluded")

def strip_epoch(text):
    return re.sub(r"^([^_]+)_\d+:", r"\1_", text)

def bad_path(path):
    return not path or path.startswith("/") or path.startswith("./") or ".." in path.split("/")

def root_for(path):
    if "toolchain-r" in path:
        return f"https://snapshot.ppa.launchpadcontent.net/ubuntu-toolchain-r/test/ubuntu/{snapshot}/"
    return f"https://snapshot.ubuntu.com/ubuntu/{snapshot}/"

files = {}
line_re = re.compile(r"^'([^']+)' (\S+) (\d+) (\S+)$")
with open(uris_path, encoding="ascii", errors="replace") as fh:
    for line in fh:
        m = line_re.match(line.strip())
        if m:
            files[strip_epoch(urllib.parse.unquote(m.group(2)))] = True

index = {}
by_name = {}
for path in sorted(glob.glob(os.path.join(lists_dir, "*_Packages"))):
    base = os.path.basename(path)
    if "toolchain-r" in base:
        root = root_for("toolchain-r")
    elif "snapshot.ubuntu.com" in base:
        root = root_for("ubuntu")
    else:
        continue
    with open(path, encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    for stanza in sysroot_closure.parse_packages_index(text):
        if "Package" in stanza and "Filename" in stanza:
            key = strip_epoch(os.path.basename(stanza["Filename"]))
            index.setdefault(key, (stanza, root))
            by_name.setdefault(stanza["Package"], []).append((stanza, root))

def row_for(stanza, root):
    sha = stanza.get("SHA256", "")
    if not re.fullmatch(r"[0-9a-f]{64}", sha):
        sys.exit(f"regenerate-sysroot-manifest: index has no SHA256 for {stanza.get('Filename')}")
    return (stanza["Package"], stanza["Version"], sha, root + stanza["Filename"])

# F: every package apt resolved for the top-level set (the full dependency set, before the minimal-closure cut).
members = {}
problems = []
for fname in sorted(files):
    pkg = fname.split("_")[0]
    # Excluded packages stay in F: minimal_closure applies the cut itself, so an alternative clause "bad | good" with
    # bad excluded is cut instead of falling through to good. They never reach the manifest rows.
    if fname not in index:
        if pkg not in excluded:
            problems.append(f"{fname}: not found in any snapshot index")
        continue
    stanza, root = index[fname]
    if pkg in excluded:
        members[stanza["Package"]] = (stanza, root)
        continue
    if not re.fullmatch(r"[0-9a-f]{64}", stanza.get("SHA256", "")):
        problems.append(f"{pkg}: index has no SHA256 for {stanza.get('Filename')}")
        continue
    members[stanza["Package"]] = (stanza, root)

if problems:
    sys.exit("regenerate-sysroot-manifest: " + "; ".join(problems))

try:
    kept, parent = sysroot_closure.minimal_closure(top, {name: stanza for name, (stanza, _root) in members.items()},
                                                   excluded)
except sysroot_closure.ClosureError as exc:
    sys.exit(f"regenerate-sysroot-manifest: {exc}")
violations = sysroot_closure.tool_violations(top, kept, parent)
if violations:
    sys.exit("regenerate-sysroot-manifest: tool package in the minimal closure: " + "; ".join(violations))
rows = [row_for(*members[name]) for name in kept]

names = [r[0] for r in rows]
if len(names) != len(set(names)):
    sys.exit("regenerate-sysroot-manifest: duplicate package names in closure")
for name in top:
    if name not in names:
        sys.exit(f"regenerate-sysroot-manifest: top-level package {name} missing from closure")

overlay_lines = []
seen_dests = set()
for spec in overlay_specs:
    parts = spec.split(":")
    if len(parts) != 3:
        sys.exit(f"regenerate-sysroot-manifest: overlay must be PKG:SRC:DEST, got {spec!r}")
    pkg, src, dest = parts
    if pkg in names:
        sys.exit(f"regenerate-sysroot-manifest: overlay package {pkg} is already in the closure")
    if bad_path(src):
        sys.exit(f"regenerate-sysroot-manifest: overlay src must be a relative path without '..': {src}")
    if not dest.startswith("usr/include/") or bad_path(dest):
        sys.exit(f"regenerate-sysroot-manifest: overlay dest must be under usr/include/ without '..': {dest}")
    if dest in seen_dests:
        sys.exit(f"regenerate-sysroot-manifest: duplicate overlay destination {dest}")
    seen_dests.add(dest)
    candidates = by_name.get(pkg, [])
    versions = sorted({stanza["Version"] for stanza, _root in candidates})
    if not candidates:
        sys.exit(f"regenerate-sysroot-manifest: overlay package {pkg} not found in the snapshot indexes")
    if len(versions) != 1:
        sys.exit(f"regenerate-sysroot-manifest: overlay package {pkg} must have exactly one version, found {versions}")
    stanza, root = candidates[0]
    row = row_for(stanza, root)
    if row[0] not in [r[0] for r in rows]:
        rows.append(row)
    overlay_lines.append((pkg, dest, src))

rows.sort(key=lambda r: r[0])
header = [
    "# pmon-sysroot-manifest: 1",
    f"# glibc-baseline: {baseline}",
    f"# gcc-version: {gcc}",
    f"# ubuntu-snapshot: {snapshot}",
    f"# ppa-snapshot: {snapshot}",
    f"# top-level: {' '.join(top)}",
]
for pkg, dest, src in sorted(overlay_lines):
    header.append(f"# overlay: {pkg} {src} {dest}")
body = [f"{name} {version} {sha} {url}" for name, version, sha, url in rows]
text = "\n".join(header + body) + "\n"
with open(output, "w", encoding="ascii", newline="\n") as fh:
    fh.write(text)
print(f"regenerate: wrote {len(rows)} packages and {len(overlay_lines)} overlay(s) to {output}", file=sys.stderr)
print(f"regenerate: manifest sha256 {hashlib.sha256(text.encode('ascii')).hexdigest()}", file=sys.stderr)
PY
