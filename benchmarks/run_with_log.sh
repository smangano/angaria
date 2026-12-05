#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 ]]; then
  printf 'Usage: %s LOG COMMAND [ARG ...]\n' "$0" >&2
  exit 2
fi

log_path=$1
shift

# Open a new log before starting the command. Retrying with the same path
# must preserve earlier diagnostics, including an empty log.
set -o noclobber
: > "$log_path"

"$@" 2>&1 | tee -a -- "$log_path"
