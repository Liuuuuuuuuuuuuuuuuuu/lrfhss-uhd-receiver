#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
packet_count="${1:-10000}"
packetizer_end_silence_ms="${2:-200}"
num_recv_frames="${3:-256}"
if [[ ! "$packet_count" =~ ^[1-9][0-9]*$ ]]; then
  echo "packet count must be a positive integer" >&2
  exit 2
fi
if [[ ! "$packetizer_end_silence_ms" =~ ^[1-9][0-9]*$ ]]; then
  echo "packetizer end silence must be a positive integer in milliseconds" >&2
  exit 2
fi
if [[ ! "$num_recv_frames" =~ ^[1-9][0-9]*$ ]]; then
  echo "UHD receive-frame count must be a positive integer" >&2
  exit 2
fi

output_dir="$project_dir/outputs/qualification"
pid_file="$output_dir/active.pid"
log_pointer="$output_dir/active.log"
mkdir -p "$output_dir"

if [[ -f "$pid_file" ]]; then
  old_pid="$(tr -cd '0-9' < "$pid_file")"
  if [[ -n "$old_pid" ]] && kill -0 "$old_pid" 2>/dev/null; then
    echo "qualification already running as PID $old_pid" >&2
    exit 1
  fi
fi

stamp="$(date -u +%Y%m%dT%H%M%SZ)"
log="$output_dir/qualification-$packet_count-${packetizer_end_silence_ms}ms-${num_recv_frames}frames-$stamp.launcher.log"
cd "$project_dir"
nohup setsid python3 scripts/run_autotx_trial.py \
  --port /dev/ttyACM0 --board B --channel 0 \
  --packets "$packet_count" --gain 0 \
  --packetizer-end-silence-ms "$packetizer_end_silence_ms" \
  --num-recv-frames "$num_recv_frames" \
  --output-dir outputs/qualification \
  >"$log" 2>&1 < /dev/null &
child_pid=$!
printf '%s\n' "$child_pid" > "$pid_file"
printf '%s\n' "$log" > "$log_pointer"

sleep 2
if ! kill -0 "$child_pid" 2>/dev/null; then
  echo "qualification process exited during startup" >&2
  tail -40 "$log" >&2 || true
  exit 1
fi
echo "qualification running: pid=$child_pid log=$log"
