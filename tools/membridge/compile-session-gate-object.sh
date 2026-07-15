#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
output_tree="$workspace/out/membridge-lowmem"
clang_bin="$workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin"

case "$output_tree" in
  "$workspace"/out/*) ;;
  *) echo "Unsafe output path: $output_tree" >&2; exit 90 ;;
esac

ulimit -v 1572864
export PATH="$clang_bin:$PATH"
export MAKEFLAGS="-j1"

rm -rf "$output_tree"
mkdir -p "$output_tree"

make \
  -C "$source_tree" \
  O="$output_tree" \
  ARCH=arm64 \
  LLVM=1 \
  LLVM_IAS=1 \
  -j1 \
  gki_defconfig

"$source_tree/scripts/kconfig/merge_config.sh" \
  -m \
  -O "$output_tree" \
  "$output_tree/.config" \
  "$source_tree/susfs_stage9_clean_ksu88_memrw_defconfig"

make \
  -C "$source_tree" \
  O="$output_tree" \
  ARCH=arm64 \
  LLVM=1 \
  LLVM_IAS=1 \
  -j1 \
  olddefconfig

/usr/bin/time -v make \
  -C "$source_tree" \
  O="$output_tree" \
  ARCH=arm64 \
  LLVM=1 \
  LLVM_IAS=1 \
  -j1 \
  V=1 \
  drivers/mem_rw/mem_rw.o

file "$output_tree/drivers/mem_rw/mem_rw.o"
sha256sum "$output_tree/drivers/mem_rw/mem_rw.o"
