#!/bin/sh
# builds the tests and the converter for this computer, into build/test
set -e
cd "$(dirname "$0")/.."
mkdir -p build/test build/gen
rm -f build/test/*.o build/test/sound build/test/sfz build/fsbank # (so that what fails to compile is missed, not an old one run)
[ -f build/gen/fe_tables.h ] || python3 vendor/felucca-engines/tools/gen_engine_tables.py build/gen/fe_tables.h
FLAGS="-O2 -g -fsanitize=undefined,address -fno-sanitize=shift -DFOMA_HOST -DFOMA_MIDI_CLOCK=1 -DFOMA_USB_AUDIO=1 -Iplatform -Ibank -Isrc -Ibuild/gen -Ivendor/felucca-engines/src -Ivendor/felucca -Wno-everything"
${CC:-cc} $FLAGS -c bank/fsbank.c -o build/test/fsbank.o &
for f in seq engine params bank sampler dx7 synths drums fx; do
  ${CC:-cc} $FLAGS -c src/$f.c -o build/test/$f.o &
done
wait
O="build/test/seq.o build/test/engine.o build/test/params.o build/test/bank.o build/test/sampler.o build/test/dx7.o build/test/synths.o build/test/drums.o build/test/fx.o"
${CC:-cc} $FLAGS test/sound.c $O -lm -o build/test/sound &
[ ! -f test/sfz.c ] || ${CC:-cc} $FLAGS test/sfz.c build/test/fsbank.o $O -lm -o build/test/sfz &
${CC:-cc} -O2 -Ibank bank/cli.c -o build/fsbank &
wait
for f in build/test/sound build/fsbank $([ ! -f test/sfz.c ] || echo build/test/sfz); do
  [ -x "$f" ] || { echo "ERROR: $f was not built"; exit 1; }
done
