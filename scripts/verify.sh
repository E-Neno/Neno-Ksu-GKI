#!/usr/bin/env bash
set -euo pipefail

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
strict_target_config=false
if [[ "${1:-}" == "--strict-target-config" ]]; then
    strict_target_config=true
elif [[ "${1:-}" != "" ]]; then
    echo "usage: $0 [--strict-target-config]" >&2
    exit 2
fi

required=(
    payload/Image
    payload/vmlinux
    payload/Module.symvers
    payload/sign-file
    payload/focaltech_touch_stock.ko
    payload/focaltech_touch_patched.ko
    metadata/device-boot-6.6.77.config
    metadata/generated.config
    metadata/kernel.release
    metadata/SHA256SUMS
)
for rel in "${required[@]}"; do
    [[ -f "$root/$rel" ]] || { echo "MISSING $rel" >&2; exit 1; }
done

(cd "$root" && sha256sum -c metadata/SHA256SUMS)

expected_release='6.6.77-4k-g8d05d8f2439f-dirty'
actual_release=$(tr -d '\r\n' < "$root/metadata/kernel.release")
if [[ "$actual_release" != "$expected_release" ]]; then
    echo "KERNEL_RELEASE=FAIL expected=$expected_release actual=$actual_release" >&2
    exit 1
fi

target_sha=1b72d25269a38e68e30bd2f2a0541fb05da1c152fbe9327c5c8f8755164f0940
generated_sha=dc12763e021fc643331bba252b218e4da64ac0163843f453b4b5e4c80336923f
actual_target_sha=$(sha256sum "$root/metadata/device-boot-6.6.77.config" | awk '{print $1}')
actual_generated_sha=$(sha256sum "$root/metadata/generated.config" | awk '{print $1}')
[[ "$actual_target_sha" == "$target_sha" ]] || { echo "TARGET_CONFIG_HASH=FAIL" >&2; exit 1; }
[[ "$actual_generated_sha" == "$generated_sha" ]] || { echo "GENERATED_CONFIG_HASH=FAIL" >&2; exit 1; }

for option in CONFIG_ANDROID_HWBP CONFIG_ANDROID_HWBP_MEM_READ CONFIG_MEM_RW CONFIG_KSU CONFIG_MODULES CONFIG_MODVERSIONS; do
    grep -q "^${option}=y$" "$root/metadata/generated.config" || {
        echo "REQUIRED_OPTION=FAIL $option" >&2
        exit 1
    }
done

if grep -q '^CONFIG_KSU_SUSFS=y$' "$root/metadata/generated.config"; then
    echo 'GENERATED_SUSFS=present'
else
    echo 'GENERATED_SUSFS=absent (expected diagnostic drift)'
fi

if [[ "$actual_target_sha" != "$actual_generated_sha" ]]; then
    echo 'CONFIG_TARGET_MATCH=FAIL (expected: public KSU/SUSFS revisions differ)'
    if [[ "$strict_target_config" == true ]]; then
        exit 3
    fi
else
    echo 'CONFIG_TARGET_MATCH=PASS'
fi

echo 'TOUCH_MODULE_LOAD=BLOCKED (vermagic 6.6.57 does not match device 6.6.77)'
echo 'FLASHABLE=FALSE'
echo 'PACKAGE_VERIFY=PASS_WITH_EXPECTED_CONFIG_DRIFT'
