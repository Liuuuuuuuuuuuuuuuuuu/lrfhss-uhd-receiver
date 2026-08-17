#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 || ! "$1" =~ ^[AB]$ ||
      ! "${2:-fixed}" =~ ^(fixed|fixed-hp|random|random-250|random-220|random-180|random-150|random-120|random-90|random-60|rp002-cr13|rp002-cr23)$ ]]; then
  echo "usage: $0 A|B [fixed|fixed-hp|random|random-250|random-220|random-180|random-150|random-120|random-90|random-60|rp002-cr13|rp002-cr23]" >&2
  exit 2
fi

board="$1"
profile="${2:-fixed}"
project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
case "$board" in
  A) expected_serial='0670FF3234584D3043215150' ;;
  B) expected_serial='066CFF3031454D3043073845' ;;
esac

shopt -s nullglob
probes=(/dev/serial/by-id/usb-STMicroelectronics_STM32_STLink_*-if02)
if [[ ${#probes[@]} -ne 1 ]]; then
  echo "refusing to flash: attach exactly one ST-Link to WSL2; found ${#probes[@]}" >&2
  exit 1
fi
if [[ "${probes[0]}" != *"$expected_serial"* ]]; then
  echo "refusing to flash board $board: attached probe is ${probes[0]}" >&2
  echo "expected ST-Link serial $expected_serial" >&2
  exit 1
fi

if [[ "$profile" == fixed ]]; then
  output_prefix='firmware'
else
  output_prefix="firmware-$profile"
fi
image="$project_dir/build/$output_prefix-$board/lr1121_autotx.ino.elf"
if [[ ! -f "$image" ]]; then
  echo "missing $image; run scripts/build_autotx_firmware.sh $profile first" >&2
  exit 1
fi

openocd_root="$HOME/.arduino15/packages/STMicroelectronics/tools/xpack-openocd/0.12.0-6"
"$openocd_root/bin/openocd" \
  -s "$openocd_root/openocd/scripts" \
  -f interface/stlink.cfg \
  -f target/stm32l4x.cfg \
  -c "program $image verify reset exit"
