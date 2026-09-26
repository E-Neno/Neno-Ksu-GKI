#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
repo_root="/mnt/d/Neno-Ksu-GKI"
stamp="$(date +%Y%m%d-%H%M%S)"
hwbp_patch="$repo_root/patches/hwbp-gki-6.6-20260811-atomic-hit-memory.patch"
session_patch="$repo_root/patches/memrw-session-gate-20260715.patch"
fragment_source="$repo_root/tools/membridge/product/membridge_hwbp_product_defconfig"
fragment_target="$source_tree/membridge_hwbp_product_defconfig"
output_boot="$repo_root/build/boot-images/candidates/boot-sukisu-gki-susfs-stage18-hwbp-atomic-memory-$stamp.img"
output_config="$repo_root/build/configs/membridge-hwbp-atomic-memory-$stamp.config"
output_log="$repo_root/build/logs/build-membridge-hwbp-atomic-memory-$stamp.log"
rollback_boot="$repo_root/build/boot-images/candidates/boot-sukisu-gki-susfs-stage9-clean-ksu88-memrw-batch-20260714.img"
baseline_boot_sha256="a12f554bbd7fa83596e801cc99f435c4c334016a0574fe998a2ae6aa8b4771b4"
hwbp_applied=0
fragment_created=0

cleanup() {
	status=$?
	if (( hwbp_applied )); then
		git -C "$source_tree" apply --reverse "$hwbp_patch" || status=80
	fi
	if (( fragment_created )); then
		find "$fragment_target" -maxdepth 0 -type f -delete
	fi
	exit "$status"
}
trap cleanup EXIT

cd "$workspace"

test -f "$source_tree/drivers/mem_rw/mem_rw.c"
test -f "$fragment_source"
test -f "$hwbp_patch"
test -f "$session_patch"
test -s "$rollback_boot"

current_baseline_sha256="$(sha256sum "$rollback_boot" | awk '{print $1}')"
if [[ "$current_baseline_sha256" != "$baseline_boot_sha256" ]]; then
	echo "Rollback boot hash changed: $current_baseline_sha256" >&2
	exit 10
fi

git -C "$source_tree" apply --reverse --check "$session_patch"
if git -C "$source_tree" apply --reverse --check "$hwbp_patch" >/dev/null 2>&1; then
	:
else
	git -C "$source_tree" apply --check "$hwbp_patch"
	git -C "$source_tree" apply "$hwbp_patch"
	hwbp_applied=1
fi

if [[ -e "$fragment_target" ]]; then
	cmp -s "$fragment_source" "$fragment_target" || {
		echo "Refusing to replace a different product fragment: $fragment_target" >&2
		exit 11
	}
else
	cp "$fragment_source" "$fragment_target"
	chmod 0644 "$fragment_target"
	fragment_created=1
fi

mkdir -p "$(dirname "$output_boot")" "$(dirname "$output_config")" \
	"$(dirname "$output_log")"

tools/bazel build //common:kernel_aarch64_dist \
	--defconfig_fragment=//common:membridge_hwbp_product_defconfig \
	--jobs=1 \
	--verbose_failures 2>&1 | tee "$output_log"

config="bazel-bin/common/kernel_aarch64_config/out_dir/.config"
boot="bazel-bin/common/kernel_aarch64_gki_artifacts/boot.img"
test -s "$boot"
test -s "$config"
grep -Fx 'CONFIG_MEM_RW=y' "$config"
grep -Fx 'CONFIG_ANDROID_HWBP=y' "$config"
grep -Fx 'CONFIG_ANDROID_HWBP_MEM_READ=y' "$config"
grep -Fx 'CONFIG_KSU=y' "$config"
grep -Fx 'CONFIG_KSU_SUSFS=y' "$config"

cp "$boot" "$output_boot"
cp "$config" "$output_config"
chmod 0644 "$output_boot" "$output_config"

if cmp -s "$output_boot" "$rollback_boot"; then
	echo "Candidate boot unexpectedly matches rollback boot" >&2
	exit 12
fi
sha256sum "$output_boot" "$output_config"
printf 'CANDIDATE_BOOT=%s\n' "$output_boot"
printf 'CANDIDATE_CONFIG=%s\n' "$output_config"
printf 'BUILD_LOG=%s\n' "$output_log"
