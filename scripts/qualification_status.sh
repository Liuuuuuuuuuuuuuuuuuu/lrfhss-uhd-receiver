#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
output_dir="$project_dir/outputs/qualification"
pid_file="$output_dir/active.pid"
log_pointer="$output_dir/active.log"

if [[ ! -f "$pid_file" || ! -f "$log_pointer" ]]; then
  echo "no qualification run has been launched"
  exit 1
fi
pid="$(tr -cd '0-9' < "$pid_file")"
log="$(head -n 1 "$log_pointer")"
if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
  echo "state=running pid=$pid"
else
  echo "state=finished pid=$pid"
fi
echo "log=$log"
grep 'TRIAL_PROGRESS' "$log" | tail -1 || true
tail -8 "$log"
