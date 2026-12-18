#!/usr/bin/env bash
set -euo pipefail

# Restrict wheel selection to the reviewed CPython 3.12 Linux runner builds.
wheels=(--only-binary=:all: --require-hashes --platform manylinux_2_28_x86_64
        --platform manylinux_2_17_x86_64 --platform manylinux2014_x86_64)
python -m pip download "${wheels[@]}" -r requirements-ci.txt -d "$RUNNER_TEMP/ci-wheels"
python -m pip install --no-index --find-links "$RUNNER_TEMP/ci-wheels" \
    --require-hashes -r requirements-ci.txt

# PlatformIO's esptool postinstall performs a separate pip install into _contrib.
export PIP_FIND_LINKS="$RUNNER_TEMP/esptool-wheels"
python -m pip download "${wheels[@]}" -r tools/esptool-ci.txt -d "$PIP_FIND_LINKS"
PIP_NO_INDEX=1 python tools/install_toolchain.py
