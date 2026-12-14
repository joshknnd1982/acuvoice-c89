#!/bin/sh
# difftest.sh CORPUSDIR OUTDIR [JOBS]
# Runs every corpus item through the original engine (oracle) and avlib,
# compares outputs byte-for-byte. Prints failures and a summary.
C=$1; O=$2; J=${3:-8}
D=${AVDATA:?set AVDATA to the AcuVoice directory (containing Lib/, Dictfls/, Ulaw08Sb/)}
ORA=${ORA:-$(dirname "$0")/../oracle/avoracle}
LIB=${LIB:-$(dirname "$0")/../build/avsay}
INI=${INI:?set INI to an acuvoice.ini for the oracle}
mkdir -p "$O"
one() {
    f=$1; b=$(basename "$f" .txt); fl=$(cat "${f%.txt}.flags")
    libfl=""; [ $((fl & 1)) -ne 0 ] && libfl="$libfl -r"; [ $((fl & 2)) -ne 0 ] && libfl="$libfl -g"
    mode=sndfil; [ -f "${f%.txt}.mode" ] && mode=$(cat "${f%.txt}.mode")
    lm=""; [ $mode = sndbuf ] && lm="-b"; [ $mode = txtfil ] && lm="-F"
    [ -f "$O/$b.ref" ] || timeout 60 $ORA -d $D/Lib/avcore.dll -i $INI $mode "$f" "$O/$b.ref" "$fl" > "$O/$b.refrc" 2>&1
    timeout 120 $LIB -s $D/Ulaw08Sb/ -d $D/Dictfls/ -t /tmp/ $libfl $lm -f "$f" "$O/$b.out" > "$O/$b.librc" 2>&1
    if cmp -s "$O/$b.ref" "$O/$b.out"; then echo "OK $b"; else echo "FAIL $b $(head -c 200 "$O/$b.librc" | tr '\n' ' ')"; fi
}
export -f one 2>/dev/null
export O D ORA LIB INI
ls "$C"/*.txt | xargs -P "$J" -I{} sh -c "$(declare -f one); one {}" > "$O/results.txt"
grep -c '^OK' "$O/results.txt" | sed 's/^/ok: /'
grep '^FAIL' "$O/results.txt" | sort | head -40
