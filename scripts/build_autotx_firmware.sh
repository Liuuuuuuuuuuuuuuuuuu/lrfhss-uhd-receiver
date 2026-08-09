#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
fqbn='STMicroelectronics:stm32:Nucleo_64:pnum=NUCLEO_L476RG'
sketch="$project_dir/firmware/lr1121_autotx"
build_id="$(git -C "$project_dir" rev-parse --short HEAD 2>/dev/null || printf unknown)"

for board in A B; do
  output="$project_dir/build/firmware-$board"
  mkdir -p "$output"
  arduino-cli compile \
    --fqbn "$fqbn" \
    --build-path "$output" \
    --build-property "compiler.cpp.extra_flags=-DAUTOTX_BOARD_ID=$board -DAUTOTX_BUILD_TAG=$build_id" \
    "$sketch"
done

sha256sum "$project_dir"/build/firmware-{A,B}/*.bin
