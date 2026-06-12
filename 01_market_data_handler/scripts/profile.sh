#!/usr/bin/env bash
# Phase 4 -- prove the tuning worked with hardware counters and kernel tracing.
set -euo pipefail
BIN="${BIN:-./build/mdh_demo}"
CORE="${CORE:-2}"

echo "== perf stat: L1 misses, branch mispredicts, IPC =="
# Run the parser pinned to CORE and read the CPU's hardware registers. Rising
# L1-dcache-load-misses or branch-misses are the physical bottlenecks; alignas(64)
# on the SPSC indices is what keeps L1 misses (false sharing) down.
if command -v perf >/dev/null; then
    taskset -c "$CORE" perf stat -d -d \
        -e cycles,instructions,branches,branch-misses,\
L1-dcache-loads,L1-dcache-load-misses,LLC-load-misses \
        "$BIN" 2>&1 | tail -25
else
    echo "  perf not installed (linux-tools). Skipping."
fi

echo
echo "== ftrace: nanoseconds a packet spends in the kernel net stack =="
# Trace from softirq receive to the socket queue; the delta is the time the
# packet spends in the OS before recvmmsg hands it to user space. RSS/IRQ tuning
# should drive this down and, more importantly, keep its variance tiny.
TRACE=/sys/kernel/debug/tracing
if [[ -d "$TRACE" && $EUID -eq 0 ]]; then
    echo function_graph > "$TRACE/current_tracer"
    echo 1 > "$TRACE/events/net/netif_receive_skb/enable"
    echo 1 > "$TRACE/events/udp/udp_fail_queue_rcv_skb/enable" 2>/dev/null || true
    echo > "$TRACE/trace"
    echo 1 > "$TRACE/tracing_on"; sleep 1; echo 0 > "$TRACE/tracing_on"
    grep -E "netif_receive|udp" "$TRACE/trace" | head -20
    echo nop > "$TRACE/current_tracer"
else
    echo "  need root + debugfs for ftrace. Skipping."
fi
