#!/bin/sh
# tests/check.sh SNDBANK_DIR DICT_DIR [JOBS]
#
# Replays tests/corpus through build/avsay and compares the status code and
# the MD5 of every output with what the original avcore.dll produced
# (tests/expected.txt). Inputs on which the original never returns ("HANG")
# must end with AV_ERR_WORKLIMIT (-1001).
set -u
SND=${1:?usage: check.sh SNDBANK_DIR/ DICT_DIR/ [JOBS]}
DICT=${2:?usage: check.sh SNDBANK_DIR/ DICT_DIR/ [JOBS]}
JOBS=${3:-4}
HERE=$(cd "$(dirname "$0")" && pwd)
AVSAY=${AVSAY:-$HERE/../build/avsay}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

if command -v md5sum >/dev/null 2>&1; then MD5="md5sum"; else MD5="md5 -r"; fi
export SND DICT AVSAY TMP MD5 HERE

grep -v '^#' "$HERE/expected.txt" | xargs -P "$JOBS" -L 1 sh -c '
id=$0; fl=$1; mode=$2; exp=$3
a=""
[ $((fl & 1)) -ne 0 ] && a="$a -r"
[ $((fl & 2)) -ne 0 ] && a="$a -g"
[ "$mode" = sndbuf ] && a="$a -b"
[ "$mode" = txtfil ] && a="$a -F"
mkdir -p "$TMP/$id"
out="$TMP/$id/out"
rc=$(cd "$TMP/$id" && AVSAY_PRINT_RC=1 "$AVSAY" -s "$SND" -d "$DICT" -t "$TMP/$id/" $a -f "$HERE/corpus/$id.txt" "$out" 2>/dev/null | sed -n "s/^rc=//p")
if [ "$exp" = HANG ]; then
    [ "$rc" = -1001 ] && echo "OK $id" || echo "FAIL $id expected work-limit stop, got rc=$rc"
    exit 0
fi
if [ -f "$out" ]; then h=$($MD5 < "$out" | cut -c1-32); else h=none; fi
[ "$rc:$h" = "$exp" ] && echo "OK $id" || echo "FAIL $id expected $exp got $rc:$h"
' > "$TMP/results.txt"

ok=$(grep -c '^OK' "$TMP/results.txt")
bad=$(grep -c '^FAIL' "$TMP/results.txt")
grep '^FAIL' "$TMP/results.txt" | head -20
echo "identical to the original: $ok   mismatches: $bad"
[ "$bad" -eq 0 ]
