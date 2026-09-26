#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
output_tree="$workspace/out/hwbp-object"
stage="$output_tree/module"
clang_bin="$workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin"
repo_source="/mnt/d/Neno-Ksu-GKI/tools/hwbp"

case "$output_tree" in
	"$workspace"/out/*) ;;
	*) echo "Unsafe output path: $output_tree" >&2; exit 90 ;;
esac

export PATH="$clang_bin:$PATH"
export MAKEFLAGS="-j1"

if [[ -d "$output_tree" ]]; then
	find "$output_tree" -depth -delete
fi
mkdir -p "$stage"
cp "$repo_source/kernel/hwbp.c" "$stage/hwbp.c"
cp "$repo_source/kernel/hwbp_uapi.h" "$stage/hwbp_uapi.h"
printf '%s\n' 'obj-m += hwbp.o' > "$stage/Makefile"
grep -Fx 'CONFIG_ANDROID_HWBP_MEM_READ=y' \
	"$repo_source/kernel/hwbp_defconfig"
python3 "$repo_source/kernel/validate-source.py"

make -C "$source_tree" O="$output_tree" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j1 gki_defconfig
make -C "$source_tree" O="$output_tree" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j1 prepare modules_prepare

/usr/bin/time -v make \
	-C "$source_tree" \
	O="$output_tree" \
	M="$stage" \
	ARCH=arm64 \
	LLVM=1 \
	LLVM_IAS=1 \
	KCFLAGS='-Werror -DCONFIG_ANDROID_HWBP_MEM_READ=1' \
	W=1 \
	-j1 \
	hwbp.o

file "$stage/hwbp.o"
sha256sum "$stage/hwbp.o"
