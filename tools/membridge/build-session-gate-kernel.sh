#!/usr/bin/env bash
set -u

if [[ "${ALLOW_FULL_KERNEL_BUILD:-0}" != "1" ]]; then
  echo "Refusing full kernel build without ALLOW_FULL_KERNEL_BUILD=1." >&2
  echo "This build exceeded the low-memory WSL limit on 2026-07-15." >&2
  exit 2
fi

workspace="/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace"
log="/mnt/d/Neno-Ksu-GKI/build/logs/build-memrw-session-gate-20260715.log"
result="/mnt/d/Neno-Ksu-GKI/build/logs/build-memrw-session-gate-20260715.exit"

cd "$workspace" || exit 2
rm -f "$result"
tools/bazel build //common:kernel_aarch64_dist \
  --defconfig_fragment=//common:susfs_stage9_clean_ksu88_memrw_defconfig \
  --jobs=1 \
  --verbose_failures >"$log" 2>&1
status=$?
printf '%s\n' "$status" >"$result"
exit "$status"
