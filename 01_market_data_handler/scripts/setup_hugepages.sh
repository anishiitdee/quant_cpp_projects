#!/usr/bin/env bash
# Phase 2 -- reserve 1GB hugepages so the receive arena costs ~zero TLB misses.
#
# Standard 4KB pages mean millions of page-table walks (and TLB misses) when you
# stream gigabytes of packets. 1GB pages cut the lookups to a handful. The C++
# side requests them via mmap(MAP_HUGETLB) (see include/mdh/feed_handler.hpp);
# this script makes the kernel actually have them.
set -euo pipefail
if [[ $EUID -ne 0 ]]; then echo "run as root" >&2; exit 1; fi

NR_1G="${NR_1G:-4}"   # number of 1GB pages to reserve

echo "== reserving $NR_1G x 1GB hugepages =="

# Prefer 1GB pages; fall back to 2MB if the CPU/boot args lack pdpe1gb.
if [[ -d /sys/kernel/mm/hugepages/hugepages-1048576kB ]]; then
    echo "$NR_1G" > /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages
    GOT=$(cat /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages)
    echo "  1GB pages now reserved: $GOT (need CONFIG + 'default_hugepagesz=1G hugepagesz=1G' in cmdline)"
else
    NR_2M="${NR_2M:-2048}"  # 2048 x 2MB = 4GB
    echo "  1GB pool absent; reserving $NR_2M x 2MB instead"
    echo "$NR_2M" > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
fi

# Mount hugetlbfs for tooling that wants a path (mmap MAP_ANONYMOUS|MAP_HUGETLB
# does not need it, but keep it for inspection).
mkdir -p /mnt/huge
mountpoint -q /mnt/huge || mount -t hugetlbfs none /mnt/huge

echo "== current hugepage status =="
grep -E "Huge" /proc/meminfo
