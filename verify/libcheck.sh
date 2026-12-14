#!/bin/sh
# libcheck.sh CORPUSDIR REFDIR [JOBS]  -- compare avlib output to stored oracle refs
# (items whose reference never completed, i.e. the original hangs, are skipped)
C=$1; R=$2; J=${3:-8}
LIB=${LIB:-$(dirname "$0")/../build/avsay}
D=${AVDATA:?set AVDATA to the AcuVoice directory (containing Lib/, Dictfls/, Ulaw08Sb/)}
T=$(mktemp -d)
export C R LIB D T
ls "$C"/*.txt | xargs -P "$J" -I{} sh -c '
f={}; b=$(basename "$f" .txt)
grep -q "^rc=" "$R/$b.refrc" 2>/dev/null || { echo "SKIP $b"; exit 0; }
fl=$(cat "${f%.txt}.flags"); a=""
[ $((fl & 1)) -ne 0 ] && a="$a -r"; [ $((fl & 2)) -ne 0 ] && a="$a -g"
mode=sndfil; [ -f "${f%.txt}.mode" ] && mode=$(cat "${f%.txt}.mode")
[ $mode = sndbuf ] && a="$a -b"; [ $mode = txtfil ] && a="$a -F"
timeout 120 $LIB -s $D/Ulaw08Sb/ -d $D/Dictfls/ -t /tmp/ $a -f "$f" "$T/$b.out" > "$T/$b.rc" 2>&1
if [ ! -f "$R/$b.ref" ] && [ ! -f "$T/$b.out" ]; then echo "OK $b";
elif cmp -s "$R/$b.ref" "$T/$b.out"; then echo "OK $b"; else echo "FAIL $b $(head -c 150 $T/$b.rc)"; fi
' > "$T/results"
echo "ok=$(grep -c ^OK "$T/results") skip=$(grep -c ^SKIP "$T/results") fail=$(grep -c ^FAIL "$T/results")"
grep ^FAIL "$T/results" | head -20
rm -rf "$T"
