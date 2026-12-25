#!/bin/sh
# builds the tests for this computer and runs them side by side; what each says is in build/test/*.txt
cd "$(dirname "$0")/.."
sh test/build.sh || exit 1
T=build/test
for i in 0 1 2 3; do
  $T/sound machines $i 4 > $T/machines$i.txt 2>&1 &
done
$T/sound fx > $T/fx.txt 2>&1 &
$T/sound seq > $T/seq.txt 2>&1 &
[ ! -f test/sfz.c ] || $T/sfz > $T/sfz.txt 2>&1 &
[ ! -f test/share.mjs ] || node test/share.mjs > $T/share.txt 2>&1 &
node test/lib.mjs > $T/lib.txt 2>&1 &
wait
grep -h "FAIL\|runtime error\|ERROR\| ok, " $T/*.txt
! grep -q "FAIL\|runtime error\|ERROR" $T/*.txt
