#!/usr/bin/env bash
#
# mayhem/build.sh -- build the SIMH fuzz targets and the PDP-8 functional test binary.
#
# Fuzz targets: one in-process libFuzzer harness (mayhem/simh_fuzz.c) per target, linked into the
# simulator it drives. The simulator's sources (exactly the list upstream's makefile compiles for
# it, read from `make -n`) are built with $SANITIZER_FLAGS $DEBUG_FLAGS and -Dmain=simh_main so the
# harness can call the real main() once for initialisation. Per-target behaviour lives in
# mayhem/targets/<target>.h. Outputs: mayhem/build/bin/<target> and <target>-standalone.
#
# Test binary: upstream's own `make pdp8` with its normal flags -> BIN/pdp8 (mayhem/test.sh runs
# the PDP-8 MAINDEC diagnostics on it).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=$(cd "$(dirname "$0")/.." && pwd)}"
# UBSan relaxation (recorded in the PR): every simulator's startup calls
# memset(sim_brk_tab, 0, 0) with sim_brk_tab == NULL (scp.c sim_brk_init), and the same
# memcpy/memset(NULL, 0) idiom recurs through SCP; it is benign and would abort every input before
# the fuzzed code runs. Only nonnull-attribute is relaxed; ASan and the rest of UBSan stay halting.
[ -z "$SANITIZER_FLAGS" ] || SANITIZER_FLAGS="$SANITIZER_FLAGS -fno-sanitize=nonnull-attribute"
# Second relaxation, sim_card.c only (recorded in the PR): it stores the card hopper as
# uint16 (*images)[1][80] and addresses card n as &(*images)[n] (sim_card.c _sim_read_deck), an
# in-bounds access of the realloc'd buffer that UBSan's array-bounds check flags for every deck of
# three or more cards. Only array-bounds, only on that file; ASan still checks the accesses.
# Coverage instrumentation for the simulator objects and the harness (the engine is linked separately).
COV_FLAGS=""
[ -z "$LIB_FUZZING_ENGINE" ] || COV_FLAGS="-fsanitize=fuzzer-no-link"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"
MAKEVARS=(NONETWORK=1 NOVIDEO=1 TESTS=0 "GCC=$CC")
OUT="$SRC/mayhem/build"
mkdir -p "$OUT/bin"

# 1) Functional-test binary: upstream's normal build (its own flags + $COVERAGE_FLAGS).
make -j"$MAYHEM_JOBS" "${MAKEVARS[@]}" ${COVERAGE_FLAGS:+"LDFLAGS_O=$COVERAGE_FLAGS"} \
    ${COVERAGE_FLAGS:+"CFLAGS_G=$COVERAGE_FLAGS"} pdp8

# 2) Sanitized simulator objects: upstream's own compile line (make -n) minus its optimisation,
#    -Werror and output, plus our flags; one object dir per simulator, shared by its targets.
# target -> simulator
declare -A TARGETS=(
    [pdp8_load]=pdp8 [pdp8_tape]=pdp8 [pdp8_script]=pdp8 [pdp8_restore]=pdp8
    [pdp11_load]=pdp11 [pdp11_disk]=pdp11
    [altairz80_imd]=altairz80 [i650_card]=i650
)

$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c mayhem/lsan_off.cc -o "$OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"

for sim in $(printf '%s\n' "${TARGETS[@]}" | sort -u); do
    line=$(make -n -B "${MAKEVARS[@]}" "$sim" 2>/dev/null | grep -E -- "-o BIN/$sim( |\$)" | tail -1 \
        | sed 's/-DSIM_COMPILER="[^"]*"//')
    [ -n "$line" ] || { echo "cannot find the $sim compile line in make -n" >&2; exit 1; }
    objdir="$OUT/obj/$sim"
    mkdir -p "$objdir"
    flags=() ; srcs=() ; libs=() ; skip=0
    read -r -a words <<< "$line"
    for w in "${words[@]:1}"; do
        if [ $skip = 1 ]; then skip=0; continue; fi
        case "$w" in
            -o) skip=1 ;;
            -O*|-Werror|-DNDEBUG*|-DSIM_COMPILER=*) ;;
            -l*) libs+=("$w") ;;
            *.c) srcs+=("$w") ;;
            *) flags+=("$w") ;;
        esac
    done
    printf '%s\n' "${flags[@]}" > "$objdir/flags"
    printf '%s\n' "${libs[@]}" > "$objdir/libs"
    : > "$objdir/objs"
    for s in "${srcs[@]}"; do
        o="$objdir/$(echo "${s#./}" | tr '/' '_' | sed 's/\.c$/.o/')"
        echo "$o" >> "$objdir/objs"
        printf '%s\0%s\0' "$s" "$o"
    done | COV_FLAGS="$COV_FLAGS" SIMFLAGS="${flags[*]}" xargs -0 -n2 -P "$MAYHEM_JOBS" sh -c \
        'x=; case "$0" in */sim_card.c|sim_card.c) x=-fno-sanitize=array-bounds ;; esac
         exec $CC -c -O1 $SANITIZER_FLAGS $x $COV_FLAGS $DEBUG_FLAGS -Dmain=simh_main $SIMFLAGS "$0" -o "$1"'
done

# 3) Harnesses: fuzzer + standalone reproducer per target.
for t in "${!TARGETS[@]}"; do
    sim="${TARGETS[$t]}"
    objdir="$OUT/obj/$sim"
    mapfile -t flags < "$objdir/flags"
    mapfile -t objs < "$objdir/objs"
    mapfile -t libs < "$objdir/libs"
    $CC -c -O1 $SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS "${flags[@]}" -include "mayhem/targets/$t.h" \
        mayhem/simh_fuzz.c -o "$OUT/obj/$t.harness.o"
    $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$OUT/obj/$t.harness.o" "${objs[@]}" \
        "$OUT/lsan_off.o" "${libs[@]}" -o "$OUT/bin/$t"
    $CXX $SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS "$OUT/standalone_main.o" "$OUT/obj/$t.harness.o" "${objs[@]}" \
        "$OUT/lsan_off.o" "${libs[@]}" -o "$OUT/bin/$t-standalone"
done
ls -l "$OUT/bin"
