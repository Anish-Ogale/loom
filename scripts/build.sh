#!/usr/bin/env bash
# Loom build entry point — wraps the build in the AGENTS.md §5 link
# semaphore (one flock for every LLVM/Clang link step) and uses the shared
# ccache. Usage:
#   scripts/build.sh [build-dir]     # default build-w1
# Configure first (once per build dir):
#   cmake -S . -B build-w1
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD_DIR="${1:-build-w1}"
export CCACHE_DIR="${CCACHE_DIR:-$HOME/.cache/ccache}"
export LOOM_LINK_FLOCK_HELD=1

echo "loom build: dir=$BUILD_DIR ccache=$CCACHE_DIR flock=/tmp/loom-link-semaphore.lock"
flock /tmp/loom-link-semaphore.lock cmake --build "$BUILD_DIR"
echo "loom build: exit=$? (flock released)"
