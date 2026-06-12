#!/usr/bin/env bash
# Phase 1 -- Hardware & Network tuning (Linux, run as root).
#
# Steers the market-data multicast flow onto a single NIC RX queue and nails
# that queue's interrupt to one CPU core, so market data never shares a core (or
# an L1 cache) with SSH / cron / other OS noise. Run BEFORE starting mdh_demo
# and pin the parsing thread to the SAME core (see CORE below).
set -euo pipefail

IFACE="${IFACE:-eth0}"        # market-data NIC
CORE="${CORE:-2}"             # core that owns the feed (IRQ + parser thread)
QUEUE="${QUEUE:-0}"           # RX queue we dedicate to market data
MCAST_IP="${MCAST_IP:-239.1.1.1}"
UDP_PORT="${UDP_PORT:-30001}"

if [[ $EUID -ne 0 ]]; then echo "run as root" >&2; exit 1; fi

echo "== NIC tuning for $IFACE: queue $QUEUE -> core $CORE =="

# 1) Quiet the NIC: disable interrupt coalescing so packets are delivered
#    immediately rather than batched on a timer (we batch in user space with
#    recvmmsg instead).
ethtool -C "$IFACE" adaptive-rx off rx-usecs 0 rx-frames 1 2>/dev/null || \
    echo "  (coalescing knobs not supported, skipping)"

# 2) Receive Side Scaling: hash ONLY this multicast flow to QUEUE 0. Everything
#    else keeps using the other queues, isolating market data.
#    Flow-type steering by destination UDP port:
ethtool -N "$IFACE" flow-type udp4 dst-port "$UDP_PORT" action "$QUEUE" 2>/dev/null || \
    echo "  (ntuple steering not supported; falling back to RPS/XPS only)"
ethtool -K "$IFACE" ntuple on 2>/dev/null || true

# 3) IRQ affinity: find the MSI-X interrupt for this queue and pin it to CORE.
#    Default kernel behaviour spreads IRQs to the least-busy core, which trashes
#    L1 locality; we hard-wire it.
MASK=$(printf '%x' $((1 << CORE)))
IRQS=$(grep -iE "${IFACE}.*(rx|q)?-?${QUEUE}\b" /proc/interrupts | awk -F: '{print $1}' | tr -d ' ')
if [[ -z "$IRQS" ]]; then
    echo "  could not auto-detect IRQ for $IFACE queue $QUEUE; list /proc/interrupts"
else
    for irq in $IRQS; do
        echo "$MASK" > "/proc/irq/$irq/smp_affinity"
        echo "  IRQ $irq -> core $CORE (mask $MASK)"
    done
fi

# 4) Stop irqbalance from undoing step 3.
systemctl stop irqbalance 2>/dev/null || true

echo "Done. Now: taskset -c $CORE ./build/mdh_demo --mcast $MCAST_IP $UDP_PORT"
