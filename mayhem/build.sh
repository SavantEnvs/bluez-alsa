#!/usr/bin/env bash
# mayhem/build.sh — build bluez-alsa's fuzz harnesses and its unit-test suite.
#
#   build-fuzz/  the project (src/, src/shared, src/dumper) with $SANITIZER_FLAGS $DEBUG_FLAGS;
#                harnesses link its libtool convenience archives.
#   build-test/  a clean normal-flags build of upstream's check-based unit tests (test.sh runs them).
# Both build dirs match upstream's .gitignore (/build*/), so `git clean -ffdX` removes them.
# Re-runnable (configure is skipped when the Makefile exists) and offline (apt deps only).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
# SanCov for libFuzzer: the project objects and harness objects need coverage instrumentation.
# UBSan's -fsanitize=function is relaxed (only when sanitizers are on): upstream passes every thread
# start/cleanup routine through a deliberate function-pointer cast (PTHREAD_FUNC/PTHREAD_CLEANUP in
# src/shared/defs.h), which that check reports on every RFCOMM/IO thread exit, i.e. on every input.
# ASan and the rest of UBSan stay on and halting.
RELAX=""
[ -z "$SANITIZER_FLAGS" ] || RELAX="-fno-sanitize=function"
FUZZ_CFLAGS="-O1 $SANITIZER_FLAGS $RELAX $DEBUG_FLAGS -fsanitize=fuzzer-no-link"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS
cd "$SRC"

CONF_OPTS=(--enable-msbc --enable-midi --enable-a2dpconf --enable-test)

# 0) autotools bootstrap (generated files are gitignored upstream)
[ -x configure ] || autoreconf --install

# 1) Sanitized project build.
mkdir -p build-fuzz
(
  cd build-fuzz
  [ -f Makefile ] || ../configure CC="$CC" CFLAGS="$FUZZ_CFLAGS" \
      LDFLAGS="$SANITIZER_FLAGS" "${CONF_OPTS[@]}"
  make -j"$MAYHEM_JOBS"
)
B="$SRC/build-fuzz"
SHARED_A="$B/src/shared/.libs/libshared.a"
DAEMON_A="$B/src/.libs/libbluealsad.a"
DUMPER_A="$B/src/dumper/.libs/libbadumper.a"
INC=(-DHAVE_CONFIG_H -I"$B" -I"$SRC/src" -I"$B/src" $(pkg-config --cflags glib-2.0 gio-unix-2.0 dbus-1 alsa bluez sbc spandsp))
LIBS=($(pkg-config --libs gio-unix-2.0 glib-2.0 dbus-1 alsa bluez sbc spandsp) -lpthread -lm)

# LeakSanitizer off at build time (leaks are not the bug class fuzzed here).
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.c" -o "$B/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$B/standalone_main.o"

# a2dpconf is a CLI: compile its main() under another name for the in-process harness.
$CC $FUZZ_CFLAGS "${INC[@]}" -Dmain=a2dpconf_main -c "$SRC/utils/a2dpconf.c" -o "$B/a2dpconf.o"

link() { # link <name> <extra objects/archives...>
  local name=$1; shift
  $CC $FUZZ_CFLAGS "${INC[@]}" -c "$SRC/mayhem/harnesses/$name.c" -o "$B/$name.o"
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$B/$name.o" "$@" "$B/lsan_off.o" "${LIBS[@]}" -o "$SRC/$name"
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS "$B/standalone_main.o" "$B/$name.o" "$@" "$B/lsan_off.o" "${LIBS[@]}" -o "$SRC/$name-standalone"
}
link fuzz_ble_midi "$SHARED_A"
link fuzz_at "$SHARED_A"
link fuzz_msbc_decode "$DAEMON_A" "$SHARED_A"
link fuzz_a2dpconf "$B/a2dpconf.o" "$SHARED_A"
link fuzz_dumper "$DUMPER_A" "$DAEMON_A" "$SHARED_A"
link fuzz_rfcomm "$DUMPER_A" "$DAEMON_A" "$SHARED_A" -lbsd
link fuzz_a2dp_sbc_sink "$DUMPER_A" "$DAEMON_A" "$SHARED_A" -lbsd
link fuzz_storage "$DUMPER_A" "$DAEMON_A" "$SHARED_A" -lbsd

# 2) Upstream unit tests, normal flags, separate tree.
TESTS="test-at test-ble-midi test-h2 test-codec-msbc test-codec-sbc test-dumper test-rtp test-utils"
mkdir -p build-test
(
  cd build-test
  [ -f Makefile ] || env -u CFLAGS -u LDFLAGS ../configure CFLAGS="-O2 -g $COVERAGE_FLAGS" \
      LDFLAGS="$COVERAGE_FLAGS" "${CONF_OPTS[@]}"
  make -j"$MAYHEM_JOBS"
  make -j"$MAYHEM_JOBS" -C test/mock libservices.la
  make -j"$MAYHEM_JOBS" -C test $TESTS
)
