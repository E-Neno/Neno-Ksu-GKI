#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
output_tree="$workspace/out/hwbp-in-tree"
validation_tree="$workspace/out/hwbp-validation-tree-$$"
patch="/mnt/d/Neno-Ksu-GKI/patches/hwbp-gki-6.6-20260817-owner-accounting.patch"
clang_bin="$workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin"

case "$output_tree" in
	"$workspace"/out/*) ;;
	*) echo "Unsafe output path: $output_tree" >&2; exit 90 ;;
esac
case "$validation_tree" in
	"$workspace"/out/hwbp-validation-tree-*) ;;
	*) echo "Unsafe validation path: $validation_tree" >&2; exit 91 ;;
esac

cleanup() {
	if git -C "$source_tree" worktree list --porcelain | \
		grep -Fqx "worktree $validation_tree"; then
		git -C "$source_tree" worktree remove --force "$validation_tree"
	fi
}
trap cleanup EXIT

export PATH="$clang_bin:$PATH"
export MAKEFLAGS="-j1"

if [[ -d "$output_tree" ]]; then
	find "$output_tree" -depth -delete
fi
git -C "$source_tree" worktree add --detach "$validation_tree" HEAD
git -C "$validation_tree" apply "$patch"
python3 /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/validate-source.py \
	"$validation_tree/drivers/misc/hwbp/hwbp.c" \
	"$validation_tree/drivers/misc/hwbp/hwbp_uapi.h"
python3 /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/validate-owner-accounting.py \
	"$validation_tree/kernel/events/hw_breakpoint.c"

make -C "$validation_tree" O="$output_tree" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j1 gki_defconfig
"$validation_tree/scripts/kconfig/merge_config.sh" \
	-m -O "$output_tree" "$output_tree/.config" \
	"$validation_tree/hwbp_defconfig"
make -C "$validation_tree" O="$output_tree" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j1 olddefconfig
grep -Fx 'CONFIG_ANDROID_HWBP=y' "$output_tree/.config"
grep -Fx 'CONFIG_ANDROID_HWBP_MEM_READ=y' "$output_tree/.config"

/usr/bin/time -v make \
	-C "$validation_tree" \
	O="$output_tree" \
	ARCH=arm64 \
	LLVM=1 \
	LLVM_IAS=1 \
	KCFLAGS=-Werror \
	W=1 \
	-j1 \
	drivers/misc/hwbp/hwbp.o

/usr/bin/time -v make \
	-C "$validation_tree" \
	O="$output_tree" \
	ARCH=arm64 \
	LLVM=1 \
	LLVM_IAS=1 \
	KCFLAGS=-Werror \
	W=1 \
	-j1 \
	kernel/events/hw_breakpoint.o

file "$output_tree/drivers/misc/hwbp/hwbp.o"
sha256sum "$output_tree/drivers/misc/hwbp/hwbp.o"
git -C "$validation_tree" diff --check
