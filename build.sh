#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Build lofi-pomodoro.f3x using fit3-toolkit. Pass `--fonts` to regenerate lofi_fonts.h first.
set -e
cd "$(dirname "$0")"
TK="${FIT3_TOOLKIT:-../fit3-toolkit}"
[ -d "$TK/src/f3x" ] || TK="../toolkit"
[ -d "$TK/src/f3x" ] || TK="../../toolkit"
[ -d "$TK/src/f3x" ] || { echo "Set FIT3_TOOLKIT=/path/to/fit3-toolkit"; exit 1; }
[ "$1" = "--fonts" ] && python3 gen_fonts.py
python3 -I "$TK/src/f3x/build_f3x.py" lofi.c lofi-pomodoro.f3x --name "Lofi Pomodoro" --icon lofi_icon.png
