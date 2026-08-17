#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
fqbn='STMicroelectronics:stm32:Nucleo_64:pnum=NUCLEO_L476RG'
sketch="$project_dir/firmware/lr1121_autotx"
build_id="$(git -C "$project_dir" rev-parse --short HEAD 2>/dev/null || printf unknown)"
if [[ -n "$(git -C "$project_dir" status --porcelain 2>/dev/null)" ]]; then
  build_id="${build_id}_dirty"
fi
profile="${1:-fixed}"

case "$profile" in
  fixed)
    profile_flags=''
    output_prefix='firmware'
    ;;
  fixed-hp)
    profile_flags='-DAUTOTX_FORCE_HIGH_POWER_PA=1'
    output_prefix='firmware-fixed-hp'
    ;;
  random)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=300UL -DAUTOTX_GAP_MAX_MS=900UL'
    output_prefix='firmware-random'
    ;;
  random-250)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=250UL -DAUTOTX_GAP_MAX_MS=500UL'
    output_prefix='firmware-random-250'
    ;;
  random-220)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=220UL -DAUTOTX_GAP_MAX_MS=400UL'
    output_prefix='firmware-random-220'
    ;;
  random-180)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=180UL -DAUTOTX_GAP_MAX_MS=350UL'
    output_prefix='firmware-random-180'
    ;;
  random-150)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=150UL -DAUTOTX_GAP_MAX_MS=300UL'
    output_prefix='firmware-random-150'
    ;;
  random-120)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=120UL -DAUTOTX_GAP_MAX_MS=240UL'
    output_prefix='firmware-random-120'
    ;;
  random-90)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=90UL -DAUTOTX_GAP_MAX_MS=180UL'
    output_prefix='firmware-random-90'
    ;;
  random-60)
    profile_flags='-DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=60UL -DAUTOTX_GAP_MAX_MS=150UL'
    output_prefix='firmware-random-60'
    ;;
  rp002-cr13)
    profile_flags='-DAUTOTX_PHY_PROFILE=1 -DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=300UL -DAUTOTX_GAP_MAX_MS=900UL'
    output_prefix='firmware-rp002-cr13'
    ;;
  rp002-cr23)
    profile_flags='-DAUTOTX_PHY_PROFILE=2 -DAUTOTX_RANDOM_HOP=1 -DAUTOTX_GAP_MIN_MS=300UL -DAUTOTX_GAP_MAX_MS=900UL'
    output_prefix='firmware-rp002-cr23'
    ;;
  *)
    echo "usage: $0 [fixed|fixed-hp|random|random-250|random-220|random-180|random-150|random-120|random-90|random-60|rp002-cr13|rp002-cr23]" >&2
    exit 2
    ;;
esac

for board in A B; do
  output="$project_dir/build/$output_prefix-$board"
  mkdir -p "$output"
  arduino-cli compile \
    --fqbn "$fqbn" \
    --build-path "$output" \
    --build-property "compiler.cpp.extra_flags=-DAUTOTX_BOARD_ID=$board -DAUTOTX_BUILD_TAG=${build_id}_${profile//-/_} $profile_flags" \
    "$sketch"
done

sha256sum "$project_dir"/build/"$output_prefix"-{A,B}/*.bin
