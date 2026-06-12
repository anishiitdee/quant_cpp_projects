// OS / kernel-boundary layer: CPU pinning, hugepage arenas, and a UDP-multicast
// receiver that batches syscalls with recvmmsg.
//
// Everything Linux-specific is guarded so the file still compiles and the demo
// still runs on macOS (where the multicast path degrades to a recvfrom loop and
// pinning/hugepages become documented no-ops). The accompanying scripts/ apply
// the parts that live outside the process (RSS queues, IRQ affinity, hugepage
// reservation).
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace mdh {

// ---- CPU pinning -----------------------------------------------------------
//
// Lock the calling thread to one core so the scheduler stops migrating it and
// the L1/L2 stays hot. Pin the parsing thread to the SAME core that the NIC
// IRQ is steered to (see scripts/tune_nic.sh) so the packet is already in L1
// when user space wakes up.
inline bool pin_thread_to_core(int core) {
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#else
    // macOS has no hard affinity API for arbitrary cores; advisory only.
    (void)core;
    return false;
#endif
}

// ---- Hugepage arena --------------------------------------------------------
//
// Back a big contiguous receive arena with 1GB/2MB hugepages so that touching
// gigabytes of packet memory costs near-zero TLB misses. Falls back to ordinary
// anonymous pages where hugepages are unavailable.
struct Arena {
    void* base = nullptr;
    std::size_t bytes = 0;
    bool huge = false;
};

inline Arena alloc_arena(std::size_t bytes) {
    Arena a;
    a.bytes = bytes;
#if defined(__linux__) && defined(MAP_HUGETLB)
    void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
    if (p != MAP_FAILED) {
        a.base = p;
        a.huge = true;
        return a;
    }
#endif
    void* p2 = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    a.base = (p2 == MAP_FAILED) ? nullptr : p2;
    return a;
}

inline void free_arena(Arena& a) {
    if (a.base) ::munmap(a.base, a.bytes);
    a.base = nullptr;
}

// ---- Multicast receiver ----------------------------------------------------

struct RecvSlot {
    const uint8_t* data;  // points into the receiver's arena (zero-copy)
    uint32_t len;
};

// Joins a UDP multicast group and pulls datagrams in batches. On Linux a single
// recvmmsg() drains up to kBatch datagrams per syscall (one context switch for
// thousands of packets); elsewhere we emulate with recvfrom.
template <std::size_t kBatch = 1024>
class McastReceiver {
public:
    // One slot per datagram, rounded up from the 1500-byte MTU for alignment.
    static constexpr std::size_t kSlotBytes = 2048;

    McastReceiver() { arena_ = alloc_arena(kBatch * kSlotBytes); }
    ~McastReceiver() {
        if (fd_ >= 0) ::close(fd_);
        free_arena(arena_);
    }

    // group: e.g. "239.1.1.1", port: e.g. 30001, iface: local bind addr or "".
    bool open(const std::string& group, uint16_t port,
              const std::string& iface = "") {
        fd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd_ < 0) return false;

        int one = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
        // Maximize the kernel receive buffer to absorb open-bell micro-bursts.
        int rcvbuf = 64 * 1024 * 1024;
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
#if defined(__linux__) && defined(SO_BUSY_POLL)
        // Keep the socket polling in-kernel instead of sleeping -> lower wakeup
        // latency at the cost of a spinning core.
        int busy_us = 50;
        ::setsockopt(fd_, SOL_SOCKET, SO_BUSY_POLL, &busy_us, sizeof(busy_us));
#endif

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd_, (sockaddr*)&addr, sizeof(addr)) < 0) return false;

        ip_mreq mreq{};
        mreq.imr_multiaddr.s_addr = ::inet_addr(group.c_str());
        mreq.imr_interface.s_addr =
            iface.empty() ? htonl(INADDR_ANY) : ::inet_addr(iface.c_str());
        if (::setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq,
                         sizeof(mreq)) < 0)
            return false;

#if defined(__linux__)
        setup_batch_buffers();
#endif
        return true;
    }

    int fd() const { return fd_; }
    bool huge_arena() const { return arena_.huge; }

    // Fill `out` with up to kBatch slots; returns the number received (0 if no
    // data is ready). Slots point into the arena and stay valid until the next
    // call to recv_batch().
    int recv_batch(RecvSlot* out) {
        uint8_t* base = (uint8_t*)arena_.base;
        if (!base) return -1;
#if defined(__linux__)
        int n = ::recvmmsg(fd_, msgs_, kBatch, MSG_DONTWAIT, nullptr);
        if (n <= 0) return n;
        for (int i = 0; i < n; ++i) {
            out[i].data = base + (std::size_t)i * kSlotBytes;
            out[i].len = msgs_[i].msg_len;
        }
        return n;
#else
        // Portable single-packet fallback.
        ssize_t r = ::recvfrom(fd_, base, kSlotBytes, MSG_DONTWAIT, nullptr,
                               nullptr);
        if (r <= 0) return (int)r;
        out[0].data = base;
        out[0].len = (uint32_t)r;
        return 1;
#endif
    }

private:
#if defined(__linux__)
    void setup_batch_buffers() {
        uint8_t* base = (uint8_t*)arena_.base;
        for (std::size_t i = 0; i < kBatch; ++i) {
            iov_[i].iov_base = base + i * kSlotBytes;
            iov_[i].iov_len = kSlotBytes;
            std::memset(&msgs_[i], 0, sizeof(msgs_[i]));
            msgs_[i].msg_hdr.msg_iov = &iov_[i];
            msgs_[i].msg_hdr.msg_iovlen = 1;
        }
    }
    struct mmsghdr msgs_[kBatch];
    struct iovec iov_[kBatch];
#endif

    int fd_ = -1;
    Arena arena_;
};

}  // namespace mdh
