#!/bin/sh
# `biopass-helper preview-session` for a camera that does not exist: the app
# reads stdout as a line protocol, so it must get exactly one ERR line and
# exit 1. No real camera is opened. Usage: run.sh <path-to-biopass-helper>
helper="$1"
out=$(timeout 30 "$helper" preview-session -c /nonexistent/biopass-camera </dev/null 2>/dev/null)
rc=$?
if [ "$rc" -eq 1 ] && [ "$out" = "ERR failed to open camera" ]; then
  echo "[PASS] a missing camera is one ERR line and exit 1"
else
  echo "[FAIL] a missing camera is one ERR line and exit 1 (exit $rc, stdout: $out)"
  exit 1
fi
