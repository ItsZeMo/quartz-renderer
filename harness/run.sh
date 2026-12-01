#!/bin/sh
# Builds the capture + encoder test harness for the iOS simulator and runs it
# on the booted simulator. Usage: harness/run.sh <out-dir>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/out}"
mkdir -p "$OUT"
SIMSDK="$(xcrun --sdk iphonesimulator --show-sdk-path)"
xcrun -sdk iphonesimulator clang++ -std=c++20 -O1 -arch arm64 -mios-simulator-version-min=14.0 \
    -isysroot "$SIMSDK" -DGLES_SILENCE_DEPRECATION -fobjc-arc -Wall -Wno-\#warnings \
    "$HERE/harness.mm" "$HERE/../src/render/texture.mm" "$HERE/../src/render/encoder.mm" \
    "$HERE/../src/render/pass.cpp" \
    -framework Foundation -framework OpenGLES -framework AVFoundation -framework CoreMedia \
    -framework CoreVideo -framework AudioToolbox -framework VideoToolbox -o "$OUT/harness"
echo "built $OUT/harness"
