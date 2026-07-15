#!/system/bin/sh

# Test-only wrapper. The production runtime must not relax /data/adb traversal.
ADB_ROOT=/data/adb
MEMBRIDGE_ROOT=/data/adb/membridge
TEST_ROOT=/data/adb/membridge/tests
RUNTIME_ROOT=/data/adb/membridge/test-runtime

adb_mode=$(stat -c %a "$ADB_ROOT") || exit 120
membridge_mode=$(stat -c %a "$MEMBRIDGE_ROOT") || exit 121
if [ "$adb_mode" != 700 ] || [ "$membridge_mode" != 700 ]; then
	echo "unexpected initial modes: $adb_mode,$membridge_mode" >&2
	exit 122
fi

restore_modes()
{
	status=$?

	trap - 0 1 2 15
	if ! chmod "$adb_mode" "$ADB_ROOT"; then
		status=123
	fi
	if ! chmod "$membridge_mode" "$MEMBRIDGE_ROOT"; then
		status=124
	fi
	current_adb_mode=$(stat -c %a "$ADB_ROOT" 2>/dev/null || echo error)
	current_membridge_mode=$(
		stat -c %a "$MEMBRIDGE_ROOT" 2>/dev/null || echo error
	)
	echo "restored_modes=$current_adb_mode,$current_membridge_mode"
	exit "$status"
}

trap restore_modes 0 1 2 15
chmod 711 "$ADB_ROOT" "$MEMBRIDGE_ROOT" || exit 125

"$TEST_ROOT/membridge_v2_process_tests" \
	--worker "$TEST_ROOT/membridge_worker_test" \
	--gateway "$TEST_ROOT/membridge_gateway_test" \
	--runtime-dir "$RUNTIME_ROOT" \
	--gateway-uid 61001 \
	--proxy-uid 61002
exit $?
