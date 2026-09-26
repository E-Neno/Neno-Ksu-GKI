#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
repo_root="/mnt/d/Neno-Ksu-GKI"
canonical="$repo_root/tools/hwbp/kernel"
patch="$repo_root/patches/hwbp-gki-6.6-20260817-owner-accounting.patch"
ptrace_patch="$repo_root/patches/ptrace-hwbp-observer-gki-6.6-20260818.patch"
base_fragment="$source_tree/susfs_stage9_clean_ksu88_memrw_defconfig"
product_fragment="$source_tree/membridge_hwbp_product"
guard="$workspace/out/membridge-hwbp-product-guard"
timestamp="${1:-$(date +%Y%m%d-%H%M%S)}"
candidate="$repo_root/build/boot-images/candidates/boot-sukisu-gki-susfs-stage19-hwbp-tagged-pointer-$timestamp.img"
config="$repo_root/build/configs/membridge-hwbp-tagged-pointer-$timestamp.config"
log="$repo_root/build/logs/build-membridge-hwbp-tagged-pointer-$timestamp.log"

restore_source() {
	if [[ -f "$guard/BUILD.bazel" ]]; then
		cp "$guard/BUILD.bazel" "$source_tree/BUILD.bazel"
	fi
	if [[ -f "$guard/misc.Kconfig" ]]; then
		cp "$guard/misc.Kconfig" "$source_tree/drivers/misc/Kconfig"
	fi
	if [[ -f "$guard/misc.Makefile" ]]; then
		cp "$guard/misc.Makefile" "$source_tree/drivers/misc/Makefile"
	fi
	if [[ -f "$guard/core.hw_breakpoint.c" ]]; then
		cp "$guard/core.hw_breakpoint.c" \
			"$source_tree/kernel/events/hw_breakpoint.c"
	fi
	if [[ -f "$guard/arm64.kernel.ptrace.c" ]]; then
		cp "$guard/arm64.kernel.ptrace.c" \
			"$source_tree/arch/arm64/kernel/ptrace.c"
	fi
	if [[ -d "$source_tree/drivers/misc/hwbp" ]]; then
		find "$source_tree/drivers/misc/hwbp" -depth -delete
	fi
	rm -f "$source_tree/hwbp_defconfig" "$product_fragment"
	if [[ -d "$guard" ]]; then
		find "$guard" -depth -delete
	fi
}

cleanup() {
	status=$?
	restore_source
	if ! git -C "$source_tree" apply --check "$patch"; then
		echo "HWBP source cleanup verification failed" >&2
		exit 91
	fi
	if ! git -C "$source_tree" apply --check "$ptrace_patch"; then
		echo "ptrace observer source cleanup verification failed" >&2
		exit 93
	fi
	exit "$status"
}

if [[ -e "$guard" ]]; then
	echo "Refusing to overwrite an existing build guard: $guard" >&2
	exit 90
fi
if [[ -e "$source_tree/drivers/misc/hwbp" ||
      -e "$source_tree/hwbp_defconfig" ||
      -e "$product_fragment" ]]; then
	echo "Refusing to build over an existing HWBP source injection" >&2
	exit 92
fi

mkdir -p "$guard" "$(dirname "$candidate")" "$(dirname "$config")" \
	"$(dirname "$log")"
cp "$source_tree/BUILD.bazel" "$guard/BUILD.bazel"
cp "$source_tree/drivers/misc/Kconfig" "$guard/misc.Kconfig"
cp "$source_tree/drivers/misc/Makefile" "$guard/misc.Makefile"
cp "$source_tree/kernel/events/hw_breakpoint.c" \
	"$guard/core.hw_breakpoint.c"
cp "$source_tree/arch/arm64/kernel/ptrace.c" \
	"$guard/arm64.kernel.ptrace.c"
trap cleanup EXIT INT TERM

git -C "$source_tree" apply --check "$patch"
git -C "$source_tree" apply --check "$ptrace_patch"
git -C "$source_tree" apply "$patch"
git -C "$source_tree" apply "$ptrace_patch"

for file in Kconfig Makefile hwbp.c hwbp_uapi.h; do
	install -m 0644 "$canonical/$file" \
		"$source_tree/drivers/misc/hwbp/$file"
	cmp -s "$canonical/$file" "$source_tree/drivers/misc/hwbp/$file"
done

cp "$base_fragment" "$product_fragment"
printf '\n' >> "$product_fragment"
cat "$canonical/hwbp_defconfig" >> "$product_fragment"

python3 - "$source_tree/BUILD.bazel" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
source = path.read_text(encoding="utf-8")
target_marker = '    "kernel_aarch64": {'
needle = '''        "make_goals": _GKI_AARCH64_MAKE_GOALS,
        "ddk_headers_archive": ":kernel_aarch64_ddk_headers_archive",
'''
replacement = '''        "make_goals": _GKI_AARCH64_MAKE_GOALS,
        "defconfig_fragments": ["membridge_hwbp_product"],
        "ddk_headers_archive": ":kernel_aarch64_ddk_headers_archive",
'''
target_start = source.index(target_marker)
target_end = source.index("\n    },", target_start)
target = source[target_start:target_end]
if target.count(needle) != 1:
    raise SystemExit("kernel_aarch64 BUILD insertion point is not unique")
target = target.replace(needle, replacement, 1)
path.write_text(
    source[:target_start] + target + source[target_end:], encoding="utf-8"
)
PY

python3 "$canonical/validate-source.py"

cd "$workspace"
tools/bazel --batch --host_jvm_args=-Xmx1400m build \
	--jobs=1 \
	--local_ram_resources=2048 \
	//common:kernel_aarch64_dist 2>&1 | tee "$log"

boot_source="$workspace/bazel-bin/common/kernel_aarch64_gki_artifacts/boot.img"
config_source="$workspace/bazel-bin/common/kernel_aarch64_config/out_dir/.config"
test -f "$boot_source"
test -f "$config_source"
test "$(stat -c %s "$boot_source")" = "67108864"
grep -Fx 'CONFIG_MEM_RW=y' "$config_source"
grep -Fx 'CONFIG_ANDROID_HWBP=y' "$config_source"
grep -Fx 'CONFIG_ANDROID_HWBP_MEM_READ=y' "$config_source"
grep -Fx 'CONFIG_KSU=y' "$config_source"
grep -Fx 'CONFIG_KSU_SUSFS=y' "$config_source"

cp "$boot_source" "$candidate"
cp "$config_source" "$config"
sha256sum "$candidate" "$config" "$log" "$patch"
printf 'candidate=%s\nconfig=%s\nlog=%s\n' "$candidate" "$config" "$log"
