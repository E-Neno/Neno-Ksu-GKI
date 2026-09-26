#!/system/bin/sh
set -eu

target=${1:-}
client=${2:-/data/vendor/membridge/bin/hwbp_client}
workdir=${3:-}

case "$workdir" in
	/data/local/tmp/hwbp-matrix-*) ;;
	*) echo "invalid work directory: $workdir" >&2; exit 2 ;;
esac

target_pid=
capture_pid=
target_log="$workdir/target.log"

cleanup()
{
	set +e
	if [ -n "$capture_pid" ]; then
		kill "$capture_pid" 2>/dev/null
		wait "$capture_pid" 2>/dev/null
	fi
	if [ -n "$target_pid" ]; then
		kill -15 "$target_pid" 2>/dev/null
		wait "$target_pid" 2>/dev/null
	fi
	case "$workdir" in
		/data/local/tmp/hwbp-matrix-*)
			find "$workdir" -depth -delete >/dev/null 2>&1
			;;
	esac
}
trap cleanup EXIT HUP INT TERM

fail()
{
	echo "FAIL: $*" >&2
	exit 1
}

count_pattern()
{
	grep -c -E -- "$1" "$2" 2>/dev/null || true
}

wait_for_ready()
{
	attempt=0
	while [ "$attempt" -lt 100 ]; do
		grep -q '^READY ' "$target_log" 2>/dev/null && return 0
		kill -0 "$target_pid" 2>/dev/null || return 1
		attempt=$((attempt + 1))
		sleep 0.05
	done
	return 1
}

wait_for_event_after()
{
	previous=$1
	attempt=0
	while [ "$attempt" -lt 100 ]; do
		current=$(count_pattern '^EVENT ' "$target_log")
		[ "$current" -gt "$previous" ] && return 0
		kill -0 "$target_pid" 2>/dev/null || return 1
		attempt=$((attempt + 1))
		sleep 0.05
	done
	return 1
}

send_trigger()
{
	case "$1" in
		r) kill -10 "$target_pid" ;;
		w) kill -12 "$target_pid" ;;
		x) kill -14 "$target_pid" ;;
		*) fail "unknown trigger $1" ;;
	esac
}

run_case()
{
	name=$1
	type=$2
	address=$3
	length=$4
	first_trigger=$5
	second_trigger=$6
	expected_type=$7
	capture_log="$workdir/$name.capture.log"
	trace_log="$workdir/$name.strace.log"

	strace -qq -e trace=ioctl -e raw=ioctl -o "$trace_log" \
		"$client" capture "$tid" "$address" "$type" "$length" 2 \
		>"$capture_log" 2>&1 &
	capture_pid=$!

	attempt=0
	while [ "$attempt" -lt 200 ]; do
		if grep -q -E ', 0x807, .* = 0$' "$trace_log" 2>/dev/null; then
			break
		fi
		kill -0 "$capture_pid" 2>/dev/null || break
		if [ $((attempt % 2)) -eq 0 ]; then
			send_trigger "$first_trigger"
		else
			send_trigger "$second_trigger"
		fi
		attempt=$((attempt + 1))
		sleep 0.05
	done

	set +e
	wait "$capture_pid"
	status=$?
	set -e
	capture_pid=
	[ "$status" -eq 0 ] || fail "$name capture exited $status"

	hits=$(count_pattern '^hit seq=' "$capture_log")
	enables=$(count_pattern ', 0x806, .* = 0$' "$trace_log")
	clears=$(count_pattern ', 0x807, .* = 0$' "$trace_log")
	metadata=$(count_pattern "configured=$address .* type=$expected_type len=$length" "$capture_log")
	[ "$hits" -eq 2 ] || fail "$name expected 2 hits, got $hits"
	[ "$enables" -eq 2 ] || fail "$name expected 2 successful enables, got $enables"
	[ "$clears" -eq 1 ] || fail "$name expected 1 successful clear, got $clears"
	[ "$metadata" -eq 2 ] || fail "$name hit metadata count is $metadata"

	before=$(count_pattern '^EVENT ' "$target_log")
	send_trigger "$first_trigger"
	wait_for_event_after "$before" || fail "$name target stopped after clear"

	echo "CASE $name PASS hits=$hits enables=$enables clears=$clears"
	echo "--- $name capture ---"
	cat "$capture_log"
	echo "--- $name ioctl trace ---"
	cat "$trace_log"
}

[ "$(id -u)" = 0 ] || fail "runner must execute as root"
[ -x "$target" ] || fail "target is not executable: $target"
[ -x "$client" ] || fail "client is not executable: $client"
command -v strace >/dev/null || fail "strace is unavailable"

"$target" >"$target_log" 2>&1 &
target_pid=$!
wait_for_ready || fail "target did not become ready"

ready=$(grep '^READY ' "$target_log" | head -n 1)
pid=$(echo "$ready" | sed -n 's/.* pid=\([0-9][0-9]*\).*/\1/p')
tid=$(echo "$ready" | sed -n 's/.* tid=\([0-9][0-9]*\).*/\1/p')
data_address=$(echo "$ready" | sed -n 's/.* data=\(0x[0-9a-f][0-9a-f]*\).*/\1/p')
exec_address=$(echo "$ready" | sed -n 's/.* exec=\(0x[0-9a-f][0-9a-f]*\).*/\1/p')
[ -n "$pid" ] && [ "$pid" = "$target_pid" ] || fail "target PID mismatch"
[ -n "$tid" ] && [ "$tid" = "$pid" ] || fail "target is not single-threaded"
[ -n "$data_address" ] || fail "missing data address"
[ -n "$exec_address" ] || fail "missing execute address"

echo "$ready"
run_case r r "$data_address" 8 r r 1
run_case rw rw "$data_address" 8 r w 3
run_case x x "$exec_address" 4 x x 4

echo "--- target events ---"
cat "$target_log"
echo "HWBP MATRIX PASS"
