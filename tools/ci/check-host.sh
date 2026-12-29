#!/usr/bin/env bash
# Compile the two freestanding loaders against the SDK. No Nikon image is needed.
set -euo pipefail
out=artifacts/ci/host
mkdir -p "$out"
flags=(--target=arm-none-eabi -mthumb -mfloat-abi=soft -Os -ffreestanding -fno-builtin
       -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector
       -Wall -Wextra -Werror -Iextensions/sdk/abi)
for source in host/entry.S host/host.c; do
    clang "${flags[@]}" -mcpu=cortex-a9 -DZ72_DUAL_HOST -c "$source" -o "$out/${source##*/}.o"
done
for source in host/slave_entry.S host/slave_startup.c host/slave_loader.c; do
    clang "${flags[@]}" -mcpu=cortex-a7 -c "$source" -o "$out/${source##*/}.o"
done
