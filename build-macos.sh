#!/usr/bin/env bash
# Run the premake build natively on a macOS (Apple Silicon) host.
#
# macOS builds are native arm64 and Metal-only (no Vulkan, NRD, FSR, XeSS or
# D3D12). This wrapper runs `premake5 gmake` + `make`, mirroring
# build-linux.sh. Stage game assets and the Redux resources afterwards with
# ./deploy.sh.

set -euo pipefail

CONFIG="release"
CLEAN=0
WITH_TEST=0
EXTRA_ARGS=()

usage() {
    cat <<'EOF'
Usage: ./build-macos.sh [release|debug] [options] [-- <extra premake args>]

Options:
    --clean              Remove build-premake/ (keeping build-premake/_deps) before generating
    -with-test           Build and run the unit tests (disabled by default)
    -h, --help           Show this help

Anything after `--` is forwarded verbatim to `premake5 gmake`.

Examples:
    ./build-macos.sh                                # native release
    ./build-macos.sh debug                          # native debug
    ./build-macos.sh release --clean                # wipe build-premake/ and rebuild
    ./build-macos.sh release -- --with-tools=no
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        release|debug)  CONFIG="$1"; shift ;;
        --clean)        CLEAN=1; shift ;;
        -with-test|--with-test)
                        WITH_TEST=1; shift ;;
        -h|--help)      usage; exit 0 ;;
        --)             shift; EXTRA_ARGS=("$@"); break ;;
        *)              echo "error: unknown argument '$1'" >&2; usage >&2; exit 1 ;;
    esac
done

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "error: build-macos.sh runs on macOS hosts" >&2
    exit 1
fi

if [[ "$(uname -m)" != "arm64" ]]; then
    # A Rosetta shell reports x86_64; the build still targets arm64 (-arch arm64),
    # but the CMake sub-builds and slangc should run natively.
    echo "warning: host reports $(uname -m); macOS builds target native arm64" >&2
fi

if [[ ! -f HPL2/extern/SDL/CMakeLists.txt ]]; then
    echo "==> Initialising git submodules"
    git submodule update --init --recursive
fi

for tool in premake5 cmake; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: $tool is required on PATH (e.g. brew install premake cmake)" >&2
        exit 1
    fi
done

if [[ "$CLEAN" == "1" ]]; then
    echo "==> Cleaning build-premake (keeping _deps)"
    if [[ -d build-premake ]]; then
        find build-premake -mindepth 1 -maxdepth 1 ! -name _deps -exec rm -rf {} +
    fi
fi

echo "==> Generating gmake project files"
TEST_OPTION="no"
if [[ "$WITH_TEST" == "1" ]]; then
    TEST_OPTION="yes"
fi
PREMAKE_ARGS=(
    "--with-tests=$TEST_OPTION"
    "--with-python-tests=$TEST_OPTION"
)
# premake 5.0.0 renamed gmake2 to gmake; beta releases still accept gmake2.
GMAKE_ACTION="gmake"
if premake5 --help 2>/dev/null | grep -qE '^[[:space:]]+gmake2[[:space:]]'; then
    GMAKE_ACTION="gmake2"
fi
if [[ ${#EXTRA_ARGS[@]} -gt 0 ]]; then
    premake5 "$GMAKE_ACTION" "${PREMAKE_ARGS[@]}" "${EXTRA_ARGS[@]}"
else
    premake5 "$GMAKE_ACTION" "${PREMAKE_ARGS[@]}"
fi

echo "==> Building ($CONFIG)"
make -C build-premake config="$CONFIG" -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

if [[ "$WITH_TEST" == "1" ]]; then
    echo "==> Running python tests"
    python3 scripts/run_python_tests.py
fi

echo "==> Build complete: build-premake/amnesia/"
