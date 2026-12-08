#!/usr/bin/env bash
# Build and run the host-native test runner (engine only; no Schwung headers needed).
#
#   scripts/test.sh                 # uses zig cc, falls back to cc/gcc/clang
#   SANITIZE=1 scripts/test.sh      # adds ASan+UBSan (needs a Linux/macOS host toolchain)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/tests"
mkdir -p "$OUT"

# The engine must not depend on Schwung: only plugin.c (the adapter) and the on-device smoke test may include its headers,
# so the core can be built elsewhere (for example as a submodule of an Android NDK project).
SCHWUNG_INC='#[[:space:]]*include[[:space:]]*[<"](audio_fx_api|plugin_api|host_api)'
if grep -rEn "$SCHWUNG_INC" "$ROOT/src/dsp" "$ROOT/tests" | grep -v -e '/src/dsp/plugin.c:' -e '/tests/device_smoke.c:'; then
    echo "error: a Schwung header is included outside plugin.c" >&2; exit 1
fi

# Spectral runs on the audio callback with fixed-size state (sp_init sizes everything): no allocation in its sources.
if grep -En '(^|[^A-Za-z0-9_])(malloc|calloc|realloc|free|aligned_alloc)[[:space:]]*\(' "$ROOT/src/dsp/spectral.c" "$ROOT/src/dsp/sp_osc.c"; then
    echo "error: Spectral allocates" >&2; exit 1
fi

if [ -n "${CC:-}" ]; then CCMD=($CC)
elif command -v zig >/dev/null; then CCMD=(zig cc)
elif command -v cc >/dev/null; then CCMD=(cc)
elif command -v gcc >/dev/null; then CCMD=(gcc)
elif command -v clang >/dev/null; then CCMD=(clang)
else echo "no C compiler found (install zig)" >&2; exit 1; fi

EXTRA=()
[ "${SANITIZE:-0}" = 1 ] && EXTRA+=(-fsanitize=address,undefined -fno-omit-frame-pointer)

EXE="$OUT/test_runner"
# VT_OUTPUT_BOOST=1: the tests measure each engine against its own ceiling; VT_OUTPUT_LOOKAHEAD=1: no output delay, so
# paths stay sample-exact. test_output_stage checks the +6 dB stage and the look-ahead.
"${CCMD[@]}" -std=c11 -O1 -g -Wall -Wextra -DVT_TEST_ALLOC -DVT_OUTPUT_BOOST=1.0f -DVT_OUTPUT_LOOKAHEAD=1 "${EXTRA[@]}" \
    -I"$ROOT/src/dsp" \
    "$ROOT/tests/test_main.c" "$ROOT/src/dsp/dsp.c" "$ROOT/src/dsp/cher.c" "$ROOT/src/dsp/daft.c" "$ROOT/src/dsp/imogen.c" "$ROOT/src/dsp/psola.c" "$ROOT/src/dsp/modes.c" "$ROOT/src/dsp/freeze.c" "$ROOT/src/dsp/demo.c" "$ROOT/src/dsp/voice.c" "$ROOT/src/dsp/verb.c" "$ROOT/src/dsp/vfx.c" "$ROOT/src/dsp/presets.c" "$ROOT/src/dsp/groove.c" "$ROOT/src/dsp/tour.c" "$ROOT/src/dsp/hm.c" "$ROOT/src/dsp/hmfx.c" "$ROOT/src/dsp/mangle.c" "$ROOT/src/dsp/spectral.c" "$ROOT/src/dsp/sp_osc.c" "$ROOT/src/dsp/fft.c" "$ROOT/src/dsp/rsbank.c" "$ROOT/src/dsp/bankmgr.c" "$ROOT/src/dsp/loopsave.c" \
    -o "$EXE" -lm

cd "$ROOT"      # tests read module.json from the repo root
"$EXE"

# The OLED widget (src/ui/canvas.js) runs in Schwung's JS host; test it with node if present.
if command -v node >/dev/null; then
    node "$ROOT/tests/canvas_test.mjs"
    node "$ROOT/tests/help_test.mjs"
else
    echo "node not found: skipping tests/canvas_test.mjs and tests/help_test.mjs"
fi
