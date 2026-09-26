#!/system/bin/sh
printf 'PROC_HEADER|pid|uid|name|threads|vmrss_kb|rssanon_kb|rssfile_kb|rssshmem_kb|vmswap_kb|vmpte_kb|vmsize_kb|oom_adj|cmdline\n'
for d in /proc/[0-9]*; do
  [ -r "$d/status" ] || continue
  pid=${d#/proc/}
  vals=$(awk '/^Uid:/ {uid=$2} /^Name:/ {name=$2} /^Threads:/ {threads=$2} /^VmRSS:/ {vmrss=$2} /^RssAnon:/ {anon=$2} /^RssFile:/ {file=$2} /^RssShmem:/ {shmem=$2} /^VmSwap:/ {swap=$2} /^VmPTE:/ {pte=$2} /^VmSize:/ {vmsize=$2} END {printf "%s|%s|%s|%s|%s|%s|%s|%s|%s|%s",uid,name,threads+0,vmrss+0,anon+0,file+0,shmem+0,swap+0,pte+0,vmsize+0}' "$d/status" 2>/dev/null)
  [ -n "$vals" ] || continue
  adj=$(cat "$d/oom_score_adj" 2>/dev/null)
  cmd=$(cat "$d/cmdline" 2>/dev/null | tr '\000' ' ' | cut -c1-180)
  echo "PROC|$pid|$vals|${adj:-NA}|$cmd"
done
