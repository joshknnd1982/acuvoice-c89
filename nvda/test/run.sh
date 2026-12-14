#!/bin/sh
# Test the NVDA driver on Linux against stand-in NVDA modules (test/fakenvda).
# Builds avlib + the DLL wrapper as a shared library (loaded as lib/x64/acuvoice.dll)
# and links the data folder of the repository.
#   AVDATA  folder with Ulaw08Sb/ and Dictfls/ (default: ../../data)
set -e
cd "$(dirname "$0")"
ROOT=$(cd ../.. && pwd)
AVDATA=${AVDATA:-$ROOT/data}
[ -d "$AVDATA/Ulaw08Sb" ] && [ -d "$AVDATA/Dictfls" ] || { echo "data not found in $AVDATA"; exit 2; }
rm -rf build/acuvoice && mkdir -p build/acuvoice/lib/x64 build/acuvoice/data
cp ../addon/synthDrivers/acuvoice/__init__.py build/acuvoice/
ln -s "$AVDATA/Ulaw08Sb" build/acuvoice/data/Ulaw08Sb
ln -s "$AVDATA/Dictfls" build/acuvoice/data/Dictfls
(cd "$ROOT" && make -j8 B=build-pic CFLAGS="-O1 -fPIC" >/dev/null)
gcc -std=c89 -pedantic -Wall -O2 -fPIC -shared -I"$ROOT/include" -o build/acuvoice/lib/x64/acuvoice.dll \
    ../dll/acuvoicedll.c "$ROOT/build-pic/libavlib.a" -lm
export AVSAY="$ROOT/build-pic/avsay" AVDATA
python3 test_driver.py
python3 stress.py
