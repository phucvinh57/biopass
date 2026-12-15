#!/bin/bash
# Table test of worse_rc (common.sh). Run it directly: it needs no guest.
set -u
# shellcheck source=common.sh
. "$(dirname "${BASH_SOURCE[0]}")/common.sh"

failures=0
# <worst so far> <rc> <expected>
while read -r worst rc want; do
  got=$(worse_rc "$worst" "$rc")
  if [ "$got" = "$want" ]; then
    echo "[PASS] worse_rc $worst $rc = $want"
  else
    echo "[FAIL] worse_rc $worst $rc = $got, expected $want"
    failures=$((failures + 1))
  fi
done <<'TABLE'
77 77 77
77 0 0
77 1 1
77 2 2
0 77 0
0 0 0
0 1 1
0 2 2
1 77 1
1 0 1
1 1 1
1 2 2
2 77 2
2 0 2
2 1 2
2 2 2
77 255 1
0 137 1
2 255 2
TABLE
[ "$failures" -eq 0 ]
