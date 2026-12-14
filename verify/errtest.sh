#!/bin/sh
# error-path comparisons: original (oracle) vs avlib
D=${AVDATA:?set AVDATA}; W=/tmp/errt; rm -rf $W; mkdir -p $W/o $W/l
ORA=${ORA:-$(dirname "$0")/../oracle/avoracle}; LIB=${LIB:-$(dirname "$0")/../build/avsay}
mkini() { sed "s|^TEMPDIR=.*|TEMPDIR=$1/|; s|^ERRORFILE=.*|ERRORFILE=$2|" ${INI:?set INI} > $1/acuvoice.ini; }
run() { # name mode flags errorfile textfile outfile
  n=$1; mode=$2; fl=$3; ef=$4; tf=$5; of=$6
  mkini $W/o $ef; mkini $W/l $ef
  rm -f $W/o/ErrFile.tmp $W/l/ErrFile.tmp $W/o/out $W/l/out
  oo=$(echo $of | sed "s|OUT|$W/o/out|"); lo=$(echo $of | sed "s|OUT|$W/l/out|")
  r1=$($ORA -d $D/Lib/avcore.dll -i $W/o/acuvoice.ini $mode $tf $oo $fl 2>/dev/null | grep -o 'rc=[0-9-]*')
  a=""; [ $((fl&1)) -ne 0 ] && a="-r"; [ $((fl&2)) -ne 0 ] && a="$a -g"
  [ $mode = sndbuf ] && a="$a -b"; [ $mode = txtfil ] && a="$a -F"
  r2=$(AVSAY_PRINT_RC=1 $LIB -s $D/Ulaw08Sb/ -d $D/Dictfls/ -t $W/l/ -e $ef $a -f $tf $lo 2>/dev/null | grep -o 'rc=[0-9-]*')
  same=yes
  [ "$r1" = "$r2" ] || same=no
  for f in out ErrFile.tmp; do
    if [ -f $W/o/$f ] || [ -f $W/l/$f ]; then cmp -s $W/o/$f $W/l/$f || same=no; fi
  done
  echo "$same  $n: orig $r1 / lib $r2  errfile=$( [ -f $W/o/ErrFile.tmp ] && wc -c < $W/o/ErrFile.tmp || echo none)"
}
printf '' > $W/empty.txt; printf 'Hello there.' > $W/hello.txt
run missing-input txtfil 0 ON $W/nope.txt OUT
run missing-input-off txtfil 0 0 $W/nope.txt OUT
run bad-outdir sndfil 0 ON $W/hello.txt /nonexistent/dir/x.wav
run bad-outdir-raw sndfil 1 ON $W/hello.txt /nonexistent/dir/x.raw
run empty-text sndfil 0 ON $W/empty.txt OUT
run empty-text-raw sndfil 1 ON $W/empty.txt OUT
run empty-buf sndbuf 0 ON $W/empty.txt OUT
run space-buf sndbuf 0 ON $(dirname "$0")/../tests/corpus/a0062.txt OUT
run ok-errfile-on sndfil 0 ON $W/hello.txt OUT
run ok-buf sndbuf 2 ON $W/hello.txt OUT
run tags-errfile txtfil 3 ON $(dirname "$0")/../tests/corpus/a0130.txt OUT
