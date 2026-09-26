#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
repo_root="/mnt/d/Neno-Ksu-GKI"
canonical="$repo_root/tools/hwbp/kernel"
core_source="$workspace/out/hwbp-owner-worktree/kernel/events/hw_breakpoint.c"
output="$repo_root/patches/hwbp-gki-6.6-20260817-owner-accounting.patch"
temp="$(mktemp -d /tmp/hwbp-patch.XXXXXX)"

cleanup() {
	if [[ -d "$temp" ]]; then
		find "$temp" -depth -delete
	fi
}
trap cleanup EXIT

test -f "$core_source"
mkdir -p "$temp/repo/drivers/misc/hwbp" "$temp/repo/kernel/events"
cp "$source_tree/drivers/misc/Kconfig" "$temp/repo/drivers/misc/Kconfig"
cp "$source_tree/drivers/misc/Makefile" "$temp/repo/drivers/misc/Makefile"
cp "$source_tree/kernel/events/hw_breakpoint.c" \
	"$temp/repo/kernel/events/hw_breakpoint.c"

git -C "$temp/repo" init -q
git -C "$temp/repo" config user.name hwbp-patch-generator
git -C "$temp/repo" config user.email hwbp-patch-generator.invalid
git -C "$temp/repo" add drivers/misc/Kconfig drivers/misc/Makefile \
	kernel/events/hw_breakpoint.c
git -C "$temp/repo" commit -q -m baseline

awk '
	/^endmenu$/ {
		print "source \"drivers/misc/hwbp/Kconfig\""
		print ""
	}
	{ print }
' "$source_tree/drivers/misc/Kconfig" > "$temp/repo/drivers/misc/Kconfig"
printf '\nobj-$(CONFIG_ANDROID_HWBP)\t+= hwbp/\n' >> \
	"$temp/repo/drivers/misc/Makefile"

cp "$canonical/Kconfig" "$temp/repo/drivers/misc/hwbp/Kconfig"
cp "$canonical/Makefile" "$temp/repo/drivers/misc/hwbp/Makefile"
cp "$canonical/hwbp.c" "$temp/repo/drivers/misc/hwbp/hwbp.c"
cp "$canonical/hwbp_uapi.h" "$temp/repo/drivers/misc/hwbp/hwbp_uapi.h"
cp "$canonical/hwbp_defconfig" "$temp/repo/hwbp_defconfig"
cp "$core_source" "$temp/repo/kernel/events/hw_breakpoint.c"
chmod 0644 \
	"$temp/repo/drivers/misc/hwbp/Kconfig" \
	"$temp/repo/drivers/misc/hwbp/Makefile" \
	"$temp/repo/drivers/misc/hwbp/hwbp.c" \
	"$temp/repo/drivers/misc/hwbp/hwbp_uapi.h" \
	"$temp/repo/hwbp_defconfig"

git -C "$temp/repo" add -N drivers/misc/hwbp hwbp_defconfig
git -C "$temp/repo" diff --binary --full-index -- \
	drivers/misc/Kconfig drivers/misc/Makefile drivers/misc/hwbp \
	hwbp_defconfig kernel/events/hw_breakpoint.c > "$output"

test -s "$output"
git -C "$source_tree" apply --check "$output"
sha256sum "$output"
