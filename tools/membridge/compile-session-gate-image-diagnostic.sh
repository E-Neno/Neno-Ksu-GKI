#!/usr/bin/env bash
set -euo pipefail

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
source_tree="$workspace/common"
output_tree="$workspace/out/membridge-lowmem-image"
clang_bin="$workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin"
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
repo_root="$(cd -- "$script_dir/../.." && pwd -P)"
gate_patch="$repo_root/patches/memrw-session-gate-20260715.patch"
config_snapshot="${MEMBRIDGE_CONFIG_SNAPSHOT:-$repo_root/build/logs/membridge-session-gate-image-diagnostic.config}"
clang="$clang_bin/clang"
ld_lld="$clang_bin/ld.lld"
required_tool_names=(
	clang
	ld.lld
	llvm-ar
	llvm-nm
	llvm-objcopy
	llvm-objdump
	llvm-readelf
	llvm-strip
)

case "$output_tree" in
	"$workspace"/out/*) ;;
	*) echo "Unsafe output path: $output_tree" >&2; exit 90 ;;
esac

for path in \
	"$source_tree/Makefile" \
	"$source_tree/scripts/config" \
	"$source_tree/scripts/kconfig/merge_config.sh" \
	"$source_tree/susfs_stage9_clean_ksu88_memrw_defconfig" \
	"$source_tree/drivers/mem_rw/mem_rw.c" \
	"$source_tree/drivers/mem_rw/mem_rw_ioctl.h" \
	"$gate_patch"; do
	if [[ ! -e "$path" ]]; then
		echo "Required source path is missing: $path" >&2
		exit 2
	fi
done

for tool_name in "${required_tool_names[@]}"; do
	tool="$clang_bin/$tool_name"
	if [[ ! -x "$tool" ]]; then
		echo "Required tool is not executable: $tool" >&2
		exit 2
	fi
done

required_gate_patterns=(
	'mem_rw_session_check('
	'case MEM_RW_BEGIN_SESSION:'
	'case MEM_RW_RENEW_SESSION:'
	'case MEM_RW_REVOKE_SESSION:'
)
for pattern in "${required_gate_patterns[@]}"; do
	if ! grep -Fq "$pattern" "$source_tree/drivers/mem_rw/mem_rw.c"; then
		echo "Session-gate source pattern is missing: $pattern" >&2
		exit 3
	fi
done
if ! grep -q 'MEM_RW_BEGIN_SESSION' \
	"$source_tree/drivers/mem_rw/mem_rw_ioctl.h"; then
	echo "The session-gate UAPI is not present in the source tree." >&2
	exit 3
fi
if ! git -C "$source_tree" apply --reverse --check "$gate_patch"; then
	echo "The complete session-gate patch is not applied to the source tree." >&2
	exit 3
fi

input_files=(
	"$source_tree/drivers/mem_rw/mem_rw.c"
	"$source_tree/drivers/mem_rw/mem_rw_ioctl.h"
	"$source_tree/susfs_stage9_clean_ksu88_memrw_defconfig"
	"$gate_patch"
)
declare -A input_digests
for input_file in "${input_files[@]}"; do
	read -r digest _ < <(sha256sum "$input_file")
	input_digests["$input_file"]="$digest"
done

# This is a per-process address-space limit, not a WSL-wide memory limit.
ulimit -v 4194304
export PATH="$clang_bin:$PATH"
export MAKEFLAGS="-j1"
trap 'sync || true' EXIT

rm -rf "$output_tree"
mkdir -p "$output_tree" "$(dirname "$config_snapshot")"

echo "NON-FLASHABLE DIAGNOSTIC BUILD: native Kbuild Image with LTO disabled"
echo "source=$source_tree"
echo "output=$output_tree"
echo "source_git_head=$(git -C "$source_tree" rev-parse HEAD)"
git -C "$source_tree" status --short -- \
	drivers/mem_rw/mem_rw.c drivers/mem_rw/mem_rw_ioctl.h
git -C "$source_tree" diff --no-ext-diff -- \
	drivers/mem_rw/mem_rw.c drivers/mem_rw/mem_rw_ioctl.h
for input_file in "${input_files[@]}"; do
	echo "input_sha256=${input_digests[$input_file]}  $input_file"
done
"$clang" --version
"$ld_lld" --version

make \
	-C "$source_tree" \
	O="$output_tree" \
	ARCH=arm64 \
	LLVM="$clang_bin/" \
	LLVM_IAS=1 \
	-j1 \
	gki_defconfig

"$source_tree/scripts/kconfig/merge_config.sh" \
	-m \
	-O "$output_tree" \
	"$output_tree/.config" \
	"$source_tree/susfs_stage9_clean_ksu88_memrw_defconfig"

"$source_tree/scripts/config" \
	--file "$output_tree/.config" \
	-e LTO_NONE \
	-d LTO_CLANG_FULL \
	-d LTO_CLANG_THIN \
	-e CFI_CLANG \
	-d CFI_PERMISSIVE

make \
	-C "$source_tree" \
	O="$output_tree" \
	ARCH=arm64 \
	LLVM="$clang_bin/" \
	LLVM_IAS=1 \
	-j1 \
	olddefconfig

required_options=(
	CONFIG_LTO_NONE=y
	CONFIG_CFI_CLANG=y
	CONFIG_MEM_RW=y
	CONFIG_COMPAT=y
	CONFIG_SECURITY=y
	CONFIG_SECURITY_SELINUX=y
	CONFIG_STACKPROTECTOR_STRONG=y
	CONFIG_SHADOW_CALL_STACK=y
	CONFIG_RANDOMIZE_BASE=y
	CONFIG_FORTIFY_SOURCE=y
	CONFIG_HARDENED_USERCOPY=y
)

for option in "${required_options[@]}"; do
	if ! grep -qx "$option" "$output_tree/.config"; then
		echo "Required final config option is missing: $option" >&2
		exit 4
	fi
done

if grep -Eq '^CONFIG_LTO_CLANG(_FULL|_THIN)?=y$' "$output_tree/.config"; then
	echo "LTO remained enabled after olddefconfig." >&2
	exit 5
fi
if grep -qx 'CONFIG_CFI_PERMISSIVE=y' "$output_tree/.config"; then
	echo "Permissive CFI is not allowed for this diagnostic." >&2
	exit 6
fi

cp "$output_tree/.config" "$config_snapshot"

/usr/bin/time -v make \
	-C "$source_tree" \
	O="$output_tree" \
	ARCH=arm64 \
	LLVM="$clang_bin/" \
	LLVM_IAS=1 \
	-j1 \
	V=1 \
	Image

image="$output_tree/arch/arm64/boot/Image"
vmlinux="$output_tree/vmlinux"
system_map="$output_tree/System.map"

for artifact in "$image" "$vmlinux" "$system_map"; do
	if [[ ! -s "$artifact" ]]; then
		echo "Expected diagnostic artifact is missing: $artifact" >&2
		exit 7
	fi
done

memrw_cmd="$output_tree/drivers/mem_rw/.mem_rw.o.cmd"
if [[ ! -s "$memrw_cmd" ]]; then
	echo "The mem_rw compiler command record is missing." >&2
	exit 8
fi
if ! grep -q -- '-fsanitize=kcfi' "$memrw_cmd" ||
	grep -q -- '-fno-sanitize=kcfi' "$memrw_cmd"; then
	echo "The mem_rw object was not compiled with non-disabled KCFI." >&2
	exit 8
fi
if grep -q -- ' -flto' "$memrw_cmd"; then
	echo "An LTO compiler flag was found in the mem_rw command record." >&2
	exit 9
fi
if ! grep -Eq '[[:space:]]mem_rw_init$' "$system_map"; then
	echo "mem_rw_init is missing from the linked diagnostic kernel." >&2
	exit 10
fi
if ! grep -Eq '[[:space:]]mem_rw_ioctl$' "$system_map"; then
	echo "mem_rw_ioctl is missing from the linked diagnostic kernel." >&2
	exit 10
fi

for input_file in "${input_files[@]}"; do
	read -r digest _ < <(sha256sum "$input_file")
	if [[ "$digest" != "${input_digests[$input_file]}" ]]; then
		echo "Build input changed while the diagnostic was running: $input_file" >&2
		exit 12
	fi
done
if ! git -C "$source_tree" apply --reverse --check "$gate_patch"; then
	echo "The session-gate patch no longer reverse-checks after the build." >&2
	exit 12
fi

file "$image" "$vmlinux"
sha256sum \
	"$image" \
	"$vmlinux" \
	"$system_map" \
	"$config_snapshot" \
	"$source_tree/drivers/mem_rw/mem_rw.c" \
	"$source_tree/drivers/mem_rw/mem_rw_ioctl.h"

echo "Diagnostic Image link completed. This output is not a flashable GKI artifact."
