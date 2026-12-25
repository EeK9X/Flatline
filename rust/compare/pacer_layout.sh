#!/bin/sh
# Checks the numbers in app/src/pacer.rs (mod at) against the C++ header both programs share a block through.
set -e
cd "$(dirname "$0")/.."
out=$(mktemp -d)
{
    echo '#include "core/pacer_protocol.h"'
    echo 'using B = spikebuster::core::PacerBlock;'
    sed -n '/^mod at {/,/^}/s/.*const \([A-Z0-9_]*\): usize = \([0-9]*\);/\1 \2/p' app/src/pacer.rs | while read -r name at; do
        case $name in
        SIZE) echo "static_assert(sizeof(B) == $at);"; continue ;;
        HDR_FIX_GAME_PEAK) f=hdrFixGamePeakNits ;; HDR_FIX_TARGET) f=hdrFixTargetNits ;;
        HDR_FIX_BRIGHTNESS) f=hdrFixBrightnessPct ;; HDR_FIX_WHITE) f=hdrFixWhiteNits ;;
        SDR_HDR_PEAK) f=sdrHdrPeakNits ;; SDR_HDR_WHITE) f=sdrHdrWhiteNits ;; SDR_HDR_FULL_FRAME) f=sdrHdrFullFrameNits ;;
        *) f=$(echo "$name" | awk -F_ '{printf tolower($1); for (i = 2; i <= NF; i++) printf substr($i, 1, 1) tolower(substr($i, 2))}') ;;
        esac
        echo "static_assert(offsetof(B, $f) == $at);"
    done
} >"$out/layout.cpp"
grep -c static_assert "$out/layout.cpp"
x86_64-w64-mingw32-g++ -std=c++20 -fsyntax-only -I../src "$out/layout.cpp"
echo "The block is laid out as the C++ header says."
