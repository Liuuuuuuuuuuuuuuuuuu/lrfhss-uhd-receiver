#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
capture_dir="${1:-$project_dir/outputs/qualification/board-b-20260809T230210Z-failures}"
receiver="${LRFHSS_RX:-$project_dir/build/lrfhss_rx}"

if [[ ! -x "$receiver" ]]; then
  echo "receiver binary not found: $receiver" >&2
  echo "build it first with: bash scripts/build_wsl.sh" >&2
  exit 2
fi

replay_case() {
  local filename="$1"
  local expected_crc="$2"
  local primary_calculated_crc="$3"
  local primary_payload="$4"
  local expected_fragment="$5"
  local expected_delta="$6"
  local expected_payload="$7"
  local capture="$capture_dir/$filename"

  if [[ ! -f "$capture" ]]; then
    echo "retained capture not found: $capture" >&2
    exit 2
  fi

  local primary_output output
  primary_output="$($receiver --file "$capture" --rate 2.5e6 --freq 923.2e6 \
    --payload-timing-list-size 1)"
  grep -Fq "Payload CRC-16     : FAIL (RX=0x$expected_crc, calc=0x$primary_calculated_crc)" \
    <<<"$primary_output"
  grep -Fq "Payload timing     : primary (candidates tried 1)" <<<"$primary_output"
  grep -Fq "Decoded payload    : $primary_payload" <<<"$primary_output"

  output="$($receiver --file "$capture" --rate 2.5e6 --freq 923.2e6)"
  grep -Fq "Payload CRC-16     : PASS (RX=0x$expected_crc, calc=0x$expected_crc)" <<<"$output"
  grep -Fq "Payload timing     : CRC-aided recovery (candidates tried 15, fragment $expected_fragment, delta $expected_delta," <<<"$output"
  grep -Fq "primary CRC RX=0x$expected_crc calc=0x$primary_calculated_crc" <<<"$output"
  grep -Fq "Decoded payload    : $expected_payload" <<<"$output"
  echo "PASS $filename: CRC=$expected_crc fragment=$expected_fragment delta=$expected_delta"
}

replay_case \
  phy_sample_6359143952.cf32 81BE 7576 \
  '4C 46 02 42 76 D5 C2 75 45 C6 12 F8 00 79 96 16 00 62 00 6F 93 20 AD 64 57 01 AA 62 7B 40 A5 16' \
  6 '-8 -> 0' \
  '4C 46 02 42 76 D5 C2 65 00 00 12 F8 00 79 96 16 00 62 00 6F 93 20 AD 64 57 01 AA 62 7B 40 A5 16'

replay_case \
  phy_sample_22946321936.cf32 9119 0932 \
  '4C 46 02 42 76 D5 C2 65 00 00 23 CF 00 DF 7D 2F 00 D5 D4 6F 3C 9D 15 F8 5A 69 07 C9 03 71 98 BE' \
  1 '8 -> 5' \
  '4C 46 02 42 76 D5 C2 65 00 00 23 CF 00 DF 7D 2F 00 85 00 67 3C 9D 15 F8 5A 69 07 C9 03 71 98 BE'

echo 'CRC-aided timing replay regression: 2/2 PASS'
