# Fixture resolver: the real resolvers report a failed invariant as JSON on
# stdout and exit non-zero, so the bridge must keep that verdict instead of
# collapsing it into "Command failed".
Write-Output '{"schema":1,"ok":false,"transport":"lan","reason":"fixture resolver refused: no on-link prefix for the target"}'
exit 1
