#!/bin/bash
# Build BaseTools once before the first build.
# Requires the packages listed in README.md.
set -e
. ./scripts/build_common.sh
make -C "$EDK2_DIR/BaseTools"
