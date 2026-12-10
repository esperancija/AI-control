#!/usr/bin/env bash
# AMD BC-250 / Bazzite monitor
# Incremental refresh: 2 Hz
# Live llama-server journal: last 5 messages

set -u
export LC_ALL=C

INTERVAL=0.5
FULL_REDRAW_EVERY=10
PAGE_SIZE=$(getconf PAGESIZE 2>/dev/null || printf 4096)
[[ $PAGE_SIZE =~ ^[0-9]+$ ]] || PAGE_SIZE=4096
FRAME=0
TOP_SWAP="N/A"
GPU=""
HWMON=""

for d in /sys/class/drm/card[0-9]*/device; do
  [[ -r "$d/vendor" ]] || continue
  if [[ $(<"$d/vendor") == 0x1002 ]]; then
    GPU=$d
    break
  fi
done

if [[ -n $GPU ]]; then
  for h in "$GPU"/hwmon/hwmon*; do
    [[ -r "$h/name" ]] || continue
    if [[ $(<"$h/name") == amdgpu ]]; then
      HWMON=$h
      break
    fi
  done
fi

read_num() {
  local value
  [[ -r "$1" ]] || return 1
  IFS= read -r value < "$1" || [[ -n "$value" ]] || return 1
  [[ $value =~ ^[0-9]+$ ]] || return 1
  printf '%s' "$value"
}

human_gib() {
  awk -v n="${1:-0}" \
    'BEGIN {printf "%.2f GiB", n/1073741824}'
}

pct() {
  awk -v n="${1:-0}" \
    'BEGIN {
      if(n<0)n=0
      if(n>100)n=100
      printf "%.1f%%", n
    }'
}

cpu_stat() {
  local _cpu user nice sys idle iowait irq softirq steal rest

  read -r _cpu user nice sys idle iowait irq softirq steal rest \
    < /proc/stat

  CPU_TOTAL=$((user+nice+sys+idle+iowait+irq+softirq+steal))
  CPU_IDLE=$((idle+iowait))
}

clock_mhz() {
  local path=$1 line result="N/A"

  [[ -r "$path" ]] || {
    printf '%s' "$result"
    return
  }

  while IFS= read -r line; do
    [[ "$line" == *'*'* ]] || continue

    if [[ "$line" =~ ([0-9]+([.][0-9]+)?)[[:space:]]*[Mm][Hh][Zz] ]]; then
      result="${BASH_REMATCH[1]} MHz"
    fi
    break
  done < "$path"

  printf '%s' "$result"
}

temperature() {
  local folder=$1 f raw label fallback=""

  [[ -d "$folder" ]] || {
    printf 'N/A'
    return
  }

  for f in "$folder"/temp*_input; do
    [[ -r "$f" ]] || continue
    raw=$(read_num "$f") || continue
    label="${f%_input}_label"

    if [[ -r "$label" ]]; then
      case "$(<"$label")" in
        *edge*|*Edge*|Tctl|Tdie|Tccd1)
          awk -v t="$raw" \
            'BEGIN {printf "%.1f °C", t/1000}'
          return
          ;;
      esac
    fi

    [[ -n "$fallback" ]] || fallback=$raw
  done

  if [[ -n "$fallback" ]]; then
    awk -v t="$fallback" \
      'BEGIN {printf "%.1f °C", t/1000}'
  else
    printf 'N/A'
  fi
}

cpu_temp() {
  local h name

  for h in /sys/class/hwmon/hwmon*; do
    [[ -r "$h/name" ]] || continue
    name=$(<"$h/name")

    case "$name" in
      k10temp|zenpower)
        temperature "$h"
        return
        ;;
    esac
  done

  printf 'N/A'
}

gpu_power() {
  local f n

  for f in "$HWMON"/power1_average "$HWMON"/power1_input; do
    n=$(read_num "$f") || continue

    awk -v n="$n" \
      'BEGIN {printf "%.2f W", n/1000000}'
    return
  done

  printf 'N/A'
}

gpu_counters() {
  local fd line key value driver cid gfx pid id
  local -A seen=()

  GPU_SUM=0
  GPU_COUNT=0

  for fd in /proc/[0-9]*/fdinfo/*; do
    [[ -r "$fd" ]] || continue

    driver=''
    cid=''
    gfx=''

    while IFS= read -r line; do
      key=${line%%:*}
      value=${line#*:}
      value=${value#${value%%[![:space:]]*}}

      case "$key" in
        drm-driver) driver=$value ;;
        drm-client-id) cid=${value%%[[:space:]]*} ;;
        drm-engine-gfx) gfx=${value%%[[:space:]]*} ;;
      esac
    done < "$fd"

    [[ $driver == amdgpu &&
       $gfx =~ ^[0-9]+$ &&
       -n $cid ]] || continue

    pid=${fd#/proc/}
    pid=${pid%%/*}
    id="$pid:$cid"

    [[ -v seen[$id] ]] && continue
    seen[$id]=1

    GPU_SUM=$((GPU_SUM+gfx))
    GPU_COUNT=$((GPU_COUNT+1))
  done
}

mem_field() {
  awk -v k="$1" \
    '$1==k":" {printf "%.0f", $2*1024; exit}' \
    /proc/meminfo
}

# ---------- Incremental terminal rendering ----------

declare -a SCREEN=()
TERM_COLS=80

get_terminal_size() {
  local rows cols

  read -r rows cols < <(stty size 2>/dev/null) || return

  if [[ $cols =~ ^[0-9]+$ ]] && ((cols > 0)); then
    TERM_COLS=$cols
  fi
}

draw_line() {
  local row=$1 content=$2
  local width=$((TERM_COLS-1))

  ((width > 0)) || width=1

  # Prevent wrapping and terminal control characters from journal
  content=${content//$'\r'/}
  content=${content//$'\033'/}
  content=${content//$'\t'/  }
  content=${content:0:width}

  [[ ${SCREEN[$row]-} == "$content" ]] && return

  SCREEN[$row]=$content

  printf '\033[%d;1H\033[2K%s' "$row" "$content"
}

# ---------- Asynchronous journal ----------

declare -a LOG_LINES=()
LOG_DIRTY=1
JOURNAL_PID=""

start_journal() {
  coproc JOURNAL {
    exec journalctl --user \
      -u llama-server.service \
      -n 100 \
      -f \
      -o cat \
      --no-pager \
      --no-hostname \
      2>&1
  }

  JOURNAL_FD=${JOURNAL[0]}
}

poll_journal() {
  local line count=0

  # Nonblocking reads: don't delay GPU/CPU updates.
  while ((count < 512)); do
    if IFS= read -r -t 0.001 line <&"$JOURNAL_FD"; then
      ((count+=1))

      # Keep each journal entry on one screen line.
      line=${line//$'\r'/}
      # Remove llama.cpp timestamp prefix: 52.43.650.077 I ...
      if [[ $line =~ task[[:space:]]+[0-9]+[[:space:]]*\|[[:space:]]*(.*)$ ]]; then
         line=${BASH_REMATCH[1]}
      fi
      line=${line//$'\033'/}
      line=${line//$'\t'/  }

      LOG_LINES+=("$line")

      if ((${#LOG_LINES[@]} > 5)); then
        LOG_LINES=("${LOG_LINES[@]:1}")
      fi

      LOG_DIRTY=1
    else
      break
    fi
  done
}

draw_journal() {
  local i start count line

  ((LOG_DIRTY)) || return

  count=${#LOG_LINES[@]}
  start=$((5-count))

  for ((i=0; i<5; i++)); do
    line=""

    if ((i >= start)); then
      line=${LOG_LINES[$((i-start))]}
    fi

    draw_line "$((19+i))" "$line"
  done

  LOG_DIRTY=0
}

# ---------- Memory ----------

draw_memory() {
  local rt ra st sf vt vu gt gu

  rt=$(mem_field MemTotal)
  ra=$(mem_field MemAvailable)
  st=$(mem_field SwapTotal)
  sf=$(mem_field SwapFree)

  draw_line 9 \
    "$(printf 'RAM   Used: %-14s Available: %-14s Total: %s' \
      "$(human_gib "$((rt-ra))")" \
      "$(human_gib "$ra")" \
      "$(human_gib "$rt")")"

  draw_line 10 \
    "$(printf 'SWAP  Used: %-14s Free:      %-14s Total: %s' \
      "$(human_gib "$((st-sf))")" \
      "$(human_gib "$sf")" \
      "$(human_gib "$st")")"

  if [[ -n $GPU ]]; then
    vt=$(read_num "$GPU/mem_info_vram_total") || vt=''
    vu=$(read_num "$GPU/mem_info_vram_used") || vu=''
    gt=$(read_num "$GPU/mem_info_gtt_total") || gt=''
    gu=$(read_num "$GPU/mem_info_gtt_used") || gu=''

    if [[ -n $vt && -n $vu ]]; then
      draw_line 11 \
        "$(printf 'VRAM  Used: %-14s Free:      %-14s Total: %s' \
          "$(human_gib "$vu")" \
          "$(human_gib "$((vt>vu?vt-vu:0))")" \
          "$(human_gib "$vt")")"
    else
      draw_line 11 'VRAM  N/A'
    fi

    if [[ -n $gt && -n $gu ]]; then
      draw_line 12 \
        "$(printf 'GTT   Used: %-14s Free:      %-14s Total: %s' \
          "$(human_gib "$gu")" \
          "$(human_gib "$((gt>gu?gt-gu:0))")" \
          "$(human_gib "$gt")")"
    else
      draw_line 12 'GTT   N/A'
    fi
  else
    draw_line 11 'VRAM / GTT N/A'
    draw_line 12 ''
  fi
}

# ---------- Swap activity / top swap consumer ----------

# pswpin/pswpout count swapped pages, not physical disk bytes.
# On zram they represent swap activity in RAM rather than file I/O.
swap_counters() {
  local key val
  SWAP_IN=0
  SWAP_OUT=0
  while read -r key val; do
    case "$key" in
      pswpin) SWAP_IN=$val ;;
      pswpout) SWAP_OUT=$val ;;
    esac
  done < /proc/vmstat
}

swap_rate() {
  local di=$((SWAP_IN-prev_swap_in))
  local dout=$((SWAP_OUT-prev_swap_out))
  local dt=$((now_ns-prev_swap_ns))
  ((di < 0)) && di=0
  ((dout < 0)) && dout=0
  if ((dt <= 0)); then
    draw_line 15 'SWAP I/O: N/A'
  else
    draw_line 15 "$(awk -v i="$di" -v o="$dout" -v p="$PAGE_SIZE" -v dt="$dt" \
      'BEGIN {printf "SWAP I/O: In %.2f MiB/s   Out %.2f MiB/s", \
        i*p*1e9/dt/1048576, o*p*1e9/dt/1048576}')"
  fi
  prev_swap_in=$SWAP_IN
  prev_swap_out=$SWAP_OUT
  prev_swap_ns=$now_ns
}

# VmSwap is the swapped anonymous private memory of a process (kB).
# Find the biggest visible user of swap; does not attribute read/write rates.
find_top_swap_process() {
  local stat pid name kb largest=0 largest_pid='' largest_name=''
  for stat in /proc/[0-9]*/status; do
    [[ -r $stat ]] || continue
    pid=${stat#/proc/}
    pid=${pid%%/*}
    name=''
    kb=0
    while read -r key value rest; do
      case "$key" in
        Name:) name=$value ;;
        VmSwap:) kb=$value; break ;;
      esac
    done < "$stat"
    [[ $kb =~ ^[0-9]+$ ]] || continue
    if ((kb > largest)); then
      largest=$kb
      largest_pid=$pid
      largest_name=$name
    fi
  done
  if ((largest > 0)); then
    TOP_SWAP=$(awk -v kb="$largest" -v name="$largest_name" -v pid="$largest_pid" \
      'BEGIN {printf "SWAP TOP: %s (PID %s)  %.2f MiB", name, pid, kb/1024}')
  else
    TOP_SWAP='SWAP TOP: none found (or processes inaccessible)'
  fi
}

# ---------- Additional memory diagnostics ----------

draw_memory_details() {
  local pid rss swap virt slab unreclaim

  pid=$(pgrep -n -x llama-server 2>/dev/null) || pid=""

  if [[ -n "$pid" && -r "/proc/$pid/status" ]]; then
    read -r rss swap virt < <(
      awk '
        /^VmRSS:/  {rss=$2}
        /^VmSwap:/ {swap=$2}
        /^VmSize:/ {virt=$2}
        END {print rss+0, swap+0, virt+0}
      ' "/proc/$pid/status"
    )

    draw_line 13 \
      "$(printf 'LLAMA RSS: %-14s Swap: %-14s VIRT: %s' \
        "$(human_gib "$((rss*1024))")" \
        "$(human_gib "$((swap*1024))")" \
        "$(human_gib "$((virt*1024))")")"
  else
    draw_line 13 'LLAMA RSS: N/A (server not running)'
  fi

  read -r slab unreclaim < <(
    awk '
      /^Slab:/       {slab=$2}
      /^SUnreclaim:/ {unreclaim=$2}
      END {print slab+0, unreclaim+0}
    ' /proc/meminfo
  )

  draw_line 14 \
    "$(printf 'KERNEL Slab: %-14s SUnreclaim: %s' \
      "$(human_gib "$((slab*1024))")" \
      "$(human_gib "$((unreclaim*1024))")")"
}

# ---------- Cleanup ----------

cleanup() {
  trap - EXIT INT TERM

  if [[ -n $JOURNAL_PID ]]; then
    kill "$JOURNAL_PID" 2>/dev/null || :
    wait "$JOURNAL_PID" 2>/dev/null || :
  fi

  # Restore cursor, terminal colors and main screen.
  printf '\033[0m\033[?25h\033[?1049l'
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# Alternate screen, hide cursor.
printf '\033[?1049h\033[?25l\033[H\033[2J'

get_terminal_size
start_journal

cpu_stat
prev_total=$CPU_TOTAL
prev_idle=$CPU_IDLE

gpu_counters
prev_gpu=$GPU_SUM
prev_count=$GPU_COUNT
prev_ns=$(date +%s%N)
swap_counters
prev_swap_in=$SWAP_IN
prev_swap_out=$SWAP_OUT
prev_swap_ns=$prev_ns
find_top_swap_process

# ---------- Main loop: 2 Hz ----------

while :; do
  sleep "$INTERVAL"

  get_terminal_size
  FRAME=$((FRAME+1))
  if ((FRAME % FULL_REDRAW_EVERY == 0)); then
    # Erase and force a redraw of every row, including unchanged journal lines.
    printf '\033[H\033[2J'
    SCREEN=()
    LOG_DIRTY=1
  fi

  now_ns=$(date +%s%N)

  cpu_stat

  delta=$((CPU_TOTAL-prev_total))
  idle_delta=$((CPU_IDLE-prev_idle))

  cpu_load=$(awk -v d="$delta" -v i="$idle_delta" \
    'BEGIN {
      if(d>0) printf "%.1f", 100*(d-i)/d
      else print 0
    }')

  prev_total=$CPU_TOTAL
  prev_idle=$CPU_IDLE

  gpu_counters

  if ((GPU_COUNT > 0 &&
       prev_count > 0 &&
       GPU_SUM >= prev_gpu &&
       now_ns > prev_ns)); then

    gpu_load=$(awk \
      -v d="$((GPU_SUM-prev_gpu))" \
      -v dt="$((now_ns-prev_ns))" \
      'BEGIN {
        v=100*d/dt
        if(v>100)v=100
        printf "%.1f%% (DRM estimate)", v
      }')
  else
    gpu_load='N/A'
  fi

  prev_gpu=$GPU_SUM
  prev_count=$GPU_COUNT
  prev_ns=$now_ns

  # Header
  draw_line 1 \
    '================ AMD BC-250 MONITOR ================'

  draw_line 2 \
    "$(date '+%F %T')  |  Refresh: 2 Hz  |  Ctrl+C to exit"

  draw_line 3 ''

  # CPU / GPU
  draw_line 4 \
    "$(printf 'CPU  Load: %-22s Temp: %s' \
      "$(pct "$cpu_load")" "$(cpu_temp)")"

  draw_line 5 \
    "$(printf 'GPU  Load: %-22s Temp: %s' \
      "$gpu_load" "$(temperature "$HWMON")")"

  draw_line 6 \
    "$(printf 'GPU  Clock: %-21s Memory clock: %s' \
      "$(clock_mhz "$GPU/pp_dpm_sclk")" \
      "$(clock_mhz "$GPU/pp_dpm_mclk")")"

  draw_line 7 \
    "GPU  Power: $(gpu_power) (amdgpu sensor, not wall power)"

  draw_line 8 ''

  # Memory
  draw_memory
  draw_memory_details

  swap_counters
  swap_rate
  if ((FRAME % FULL_REDRAW_EVERY == 0)); then
    find_top_swap_process
  fi
  draw_line 16 "$TOP_SWAP"
  draw_line 17 ''

  # Journal
  draw_line 18 \
    '---------------- llama-server.service (live) ----------------'

  poll_journal
  draw_journal

  # Leave cursor below the dashboard.
  printf '\033[25;1H'
done
