#!/usr/bin/env bash
# Build and run the scene-isolated texture upload test suite.
#
# Uses the vendored Catch2 v2 single header and builds the pipeline sources
# directly; only a C++17 compiler and pthread are required (no network, no
# SFML/Graphics dependencies). Extra arguments are forwarded to Catch2, e.g.
#   ./run_tests.sh "[concurrency]"
# Override the output directory with BUILD_DIR=/path/to/dir.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-/tmp/texture-upload-tests}"
BIN="${BUILD_DIR}/texture_upload_tests"
CXX="${CXX:-g++}"

mkdir -p "${BUILD_DIR}"

"${CXX}" -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow \
  -isystem "${SCRIPT_DIR}/third_party" \
  -I"${REPO_ROOT}/include" \
  "${SCRIPT_DIR}/TextureUpload.test.cpp" \
  "${REPO_ROOT}/src/SFML/TextureUpload/TextureDescriptor.cpp" \
  "${REPO_ROOT}/src/SFML/TextureUpload/BandwidthLimiter.cpp" \
  "${REPO_ROOT}/src/SFML/TextureUpload/SceneTextureStore.cpp" \
  "${REPO_ROOT}/src/SFML/TextureUpload/TextureUploadService.cpp" \
  -pthread -o "${BIN}"

"${BIN}" "$@"
