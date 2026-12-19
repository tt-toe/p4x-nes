#!/bin/bash
# Host tests of the puNES core.
#   tests/run_core_tests.sh              about 2 minutes: all tests, mappers of the required list only
#   tests/run_core_tests.sh full         all mapper numbers under ASan and UBSan, several minutes
#   tests/run_core_tests.sh reference    rewrites tests/reference/ (only for intended output changes)
set -euo pipefail
cd "$(dirname "$0")/.."
core=components/punes_core out=tests/build/core mode=${1:-quick}
includes=(-I$core/compat -I$core/include -I$core/src -I$core/upstream -I$core/upstream/core)
export ROOT=$PWD
jobs=$(nproc)

# build <directory> <flags>: compiles what is newer than its object file
build() {
    local dir=$out/$1 flags=$2 newest
    mkdir -p "$dir"
    newest=$(find $core -name '*.h' -printf '%T@ %p\n' | sort -n | tail -1 | cut -d' ' -f2-)
    [ ! -f "$dir/stamp" ] || [ "$newest" -ot "$dir/stamp" ] || rm -f "$dir"/*.o
    touch "$dir/stamp"
    find $core/src $core/upstream -name '*.c' -o -name '*.cpp' | while read -r file; do
        object=$dir/$(basename "$file").o
        [ "$object" -nt "$file" ] || echo "$file $object"
    done | xargs -r -P "$jobs" -L1 bash -c '
        case $0 in *.c) cc=gcc;; *) cc=g++;; esac
        $cc '"$flags ${includes[*]}"' -w -c "$0" -o "$1"'
    for test in core input lazy mappers mixer; do
        gcc $flags -Wall -Wextra "${includes[@]}" -c tests/test_$test.c -o "$dir/test_$test.to"
        g++ $flags "$dir/test_$test.to" "$dir"/*.o -lm -lpthread -o "$dir/test_$test"
    done
}

build fast "-O2"
build checked "-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"

$out/checked/test_mixer
$out/checked/test_input

rom=roms/poker_shootem.nes reference=tests/reference/poker_shootem.txt
$out/fast/test_core $rom 3600 > $out/run1.txt 2>/dev/null & run=$!
$out/fast/test_core $rom 3600 --state 2> $out/state.txt & state=$!
$out/checked/test_core $rom 3600 > $out/run2.txt 2>/dev/null
wait $run
wait $state || { cat $out/state.txt; exit 1; }
echo "demo ROM: states restore the exact output"
cmp $out/run1.txt $out/run2.txt
# every 60th frame and the hash of all 3,600 lines
{ awk 'NR % 60 == 0' $out/run1.txt; sha256sum < $out/run1.txt; } > $out/summary.txt
if [ "$mode" = reference ]; then
    mkdir -p tests/reference
    cp $out/summary.txt $reference
fi
diff $reference $out/summary.txt && echo "demo ROM: matches the reference"

if [ "$mode" = full ]; then
    mappers=$(seq 0 600)
else
    mappers="0 1 2 3 4 5 7 8 9 11 15 16 18 19 21 22 23 24 25 32 33 34 40 64 65 66 70 75 78 79 85 94 99 231"
fi
echo $mappers | tr ' ' '\n' | xargs -P "$jobs" -I{} $out/checked/test_mappers {} {} 3 > $out/mappers.txt 2>&1 ||
    { grep -v ' 0 with failures$' $out/mappers.txt; exit 1; }
awk '/^[0-9]+\.\./ {n += $2} END {print "mappers: " n " tested, no failures"}' $out/mappers.txt

# random programs: the event-driven path against the cycle-by-cycle path
lazy() {
    echo $mappers | tr ' ' '\n' | xargs -P "$jobs" -I{} "$1/test_lazy" {} {} "$2" "$3" > $out/lazy.txt 2>/dev/null ||
        { grep -v ' 0 with failures$' $out/lazy.txt; exit 1; }
    awk '/^[0-9]+\.\./ {n += $2} END {print "fast path: " n " mappers on it, no differences"}' $out/lazy.txt
}
lazy $out/checked 20 2
lazy $out/fast 60 4
