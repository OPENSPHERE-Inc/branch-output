#!/usr/bin/env bash
# build-obs.sh — Build an OBS Studio release from its official source tarball into
# .claude/tmp/regression-linux-obs-<version>/install, reusing a completed build.
# NVENC is built against nv-codec-headers fetched at a pinned tag, not the system's headers.
# The source and build trees are deleted after a successful install.
# Usage: build-obs.sh <version>
# Prints the install prefix on success.

set -euo pipefail

version="${1:?usage: build-obs.sh <version>}"
script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(git -C "${script_dir}" rev-parse --show-toplevel)"
obs_dir="${repo_root}/.claude/tmp/regression-linux-obs-${version}"
install_dir="${obs_dir}/install"
stamp="${obs_dir}/build.ok"
asset="OBS-Studio-${version}-Sources.tar.gz"
nvcodec_dir="${obs_dir}/nv-codec-headers"

# obs-nvenc rejects a driver whose NVENC API is older than the headers it was built with.
# API 13.0 is the newest that the 580 driver branch, the last one for Maxwell / Pascal, supports.
nvcodec_repo="https://github.com/FFmpeg/nv-codec-headers.git"
nvcodec_tag="n13.0.19.1"
nvcodec_commit="88fee5c37318c991a8762d423530f91681e32e3a"
stamp_content="${version} nv-codec-headers ${nvcodec_tag}"

if [[ -f "${stamp}" && "$(cat "${stamp}")" == "${stamp_content}" \
    && -x "${install_dir}/bin/obs" ]]; then
    echo "${install_dir}"
    exit 0
fi

run_logged() {
    local log="$1"
    shift
    if ! "$@" >"${log}" 2>&1; then
        tail -n 30 "${log}" >&2
        echo "Error: '$*' failed; see ${log}" >&2
        exit 1
    fi
}

mkdir -p "${obs_dir}"
"${repo_root}/.claude/scripts/del-tmp.sh" "${obs_dir}/src" "${obs_dir}/build" "${nvcodec_dir}" \
    "${install_dir}" "${stamp}"

digest="$(gh release view "${version}" --repo obsproject/obs-studio --json assets \
    --jq ".assets[] | select(.name == \"${asset}\") | .digest")"
if [[ "${digest}" != sha256:* ]]; then
    echo "Error: release ${version} lists no SHA-256 digest for ${asset}" >&2
    exit 1
fi
if ! echo "${digest#sha256:}  ${obs_dir}/${asset}" | sha256sum --check --status - 2>/dev/null; then
    gh release download "${version}" --repo obsproject/obs-studio --pattern "${asset}" \
        --dir "${obs_dir}" --clobber
    echo "${digest#sha256:}  ${obs_dir}/${asset}" | sha256sum --check --quiet -
fi

mkdir -p "${obs_dir}/src"
tar -xzf "${obs_dir}/${asset}" -C "${obs_dir}/src" --strip-components=1

run_logged "${obs_dir}/nv-codec-headers.log" git -c advice.detachedHead=false clone --depth 1 \
    --branch "${nvcodec_tag}" "${nvcodec_repo}" "${nvcodec_dir}"
if [[ "$(git -C "${nvcodec_dir}" rev-parse HEAD)" != "${nvcodec_commit}" ]]; then
    echo "Error: nv-codec-headers ${nvcodec_tag} is not commit ${nvcodec_commit}" >&2
    exit 1
fi
make -s -C "${nvcodec_dir}" PREFIX="${nvcodec_dir}"

# The tarball has no .git, so the version must be given explicitly.
# ENABLE_RELOCATABLE gives the binaries an $ORIGIN-relative RUNPATH; without it,
# /etc/ld.so.conf.d may resolve libobs to the OBS installed on the machine.
run_logged "${obs_dir}/configure.log" env PKG_CONFIG_PATH="${nvcodec_dir}" \
    cmake -S "${obs_dir}/src" -B "${obs_dir}/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_INSTALL_PREFIX="${install_dir}" \
    -DOBS_VERSION_OVERRIDE="${version}" \
    -DENABLE_RELOCATABLE=ON \
    -DFFnvcodec_INCLUDE_DIR="${nvcodec_dir}/include" \
    -DENABLE_BROWSER=OFF \
    -DENABLE_AJA=OFF \
    -DENABLE_VLC=OFF \
    -DENABLE_WEBRTC=OFF
if ! grep -qF "Found FFnvcodec: ${nvcodec_dir}/include" "${obs_dir}/configure.log"; then
    echo "Error: configure did not use ${nvcodec_dir}/include; see ${obs_dir}/configure.log" >&2
    exit 1
fi
run_logged "${obs_dir}/build.log" cmake --build "${obs_dir}/build"
run_logged "${obs_dir}/install.log" cmake --install "${obs_dir}/build"

# shellcheck disable=SC2016
if ! readelf -d "${install_dir}/bin/obs" | grep -q 'RUNPATH.*\$ORIGIN'; then
    echo "Error: ${install_dir}/bin/obs has no \$ORIGIN-relative RUNPATH" >&2
    exit 1
fi

"${repo_root}/.claude/scripts/del-tmp.sh" "${obs_dir}/src" "${obs_dir}/build" "${nvcodec_dir}"
echo "${stamp_content}" >"${stamp}"
echo "${install_dir}"
