// Experimental Virtual-LAN (10.240.0.0/24) tunnel bridging Winsock UDP/TCP
// sockets onto the Cloudflare Workers WebSocket relay.
#define _GNU_SOURCE
#include "pvp_tunnel.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum {
    PVP_PROTO_UDP       = 1,
    PVP_PROTO_TCP_OPEN  = 2,
    PVP_PROTO_TCP_DATA  = 3,
    PVP_PROTO_TCP_CLOSE = 4,
    PVP_HEADER_BYTES    = 8,
    PVP_MAX_FRAME       = 16384,
    PVP_MAX_UDP_BINDS   = 32,
    PVP_MAX_TCP_CONNS   = 32,
    PVP_MAX_SLOT        = 250,
    PVP_LOOPBACK_MAGIC  = 0x50565242u, // "BRVP" little-endian
};

typedef struct {
    int fd;
    int socktype;
    uint16_t port_host;
    uint32_t vip_be;
} BoundSocket;

typedef struct {
    bool used;
    bool outbound;
    uint8_t remote_slot;
    uint16_t conn_id;
    uint16_t remote_port;
    int guest_fd;        // only set for outbound (dup2'd socketpair[0])
    int pump_fd;         // backend fd polled by pump thread
    uint16_t local_ephemeral_port; // for inbound loopback connect -> accept peer rewrite
} VirtualTcp;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint32_t g_local_slot = 0;
static PvpSendCallback g_send_cb = NULL;
static BoundSocket g_binds[PVP_MAX_UDP_BINDS];
static VirtualTcp g_tcp[PVP_MAX_TCP_CONNS];
static uint16_t g_next_conn_id = 1000;
static int g_udp_inject_fd = -1;
static int g_wake_pipe[2] = { -1, -1 };
static bool g_pump_started = false;
static uint32_t g_last_bcast_hash = 0;
static uint16_t g_last_bcast_port = 0;
static int64_t g_last_bcast_ms = 0;

static int64_t pvp_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static uint32_t pvp_fnv1a(const uint8_t *data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) h = (h ^ data[i]) * 16777619u;
    return h;
}

static inline bool is_virtual_subnet(uint32_t ip_be) {
    uint32_t h = ntohl(ip_be);
    return (h & 0xFFFFFF00u) == 0x0AF00000u; // 10.240.0.0/24
}

static inline uint32_t slot_to_ip_be(uint8_t slot) {
    return htonl(0x0AF00000u | (uint32_t)slot);
}

static void wake_pump(void) {
    if (g_wake_pipe[1] >= 0) {
        uint8_t b = 1;
        ssize_t ignored = write(g_wake_pipe[1], &b, 1);
        (void)ignored;
    }
}

static void send_relay_frame(uint8_t dst_slot, uint8_t proto, uint8_t flags,
                             uint16_t src_port, uint16_t dst_port,
                             const uint8_t *payload, size_t payload_len) {
    PvpSendCallback cb;
    uint8_t slot = (uint8_t)atomic_load_explicit(&g_local_slot, memory_order_acquire);
    if (!slot || payload_len + PVP_HEADER_BYTES > PVP_MAX_FRAME) return;
    pthread_mutex_lock(&g_lock);
    cb = g_send_cb;
    pthread_mutex_unlock(&g_lock);
    if (!cb) return;

    uint8_t stack_buf[2048];
    size_t total = PVP_HEADER_BYTES + payload_len;
    uint8_t *buf = total <= sizeof(stack_buf) ? stack_buf : malloc(total);
    if (!buf) return;
    buf[0] = dst_slot;
    buf[1] = slot;
    buf[2] = proto;
    buf[3] = flags;
    buf[4] = (uint8_t)(src_port >> 8);
    buf[5] = (uint8_t)(src_port & 0xFFu);
    buf[6] = (uint8_t)(dst_port >> 8);
    buf[7] = (uint8_t)(dst_port & 0xFFu);
    if (payload_len) memcpy(buf + PVP_HEADER_BYTES, payload, payload_len);
    cb(buf, total);
    if (buf != stack_buf) free(buf);
}

static void close_tcp_slot_locked(VirtualTcp *c, bool notify_remote) {
    if (!c->used) return;
    uint8_t rslot = c->remote_slot;
    uint16_t cid = c->conn_id;
    uint16_t rport = c->remote_port;
    int pfd = c->pump_fd;
    c->used = false;
    c->pump_fd = -1;
    c->guest_fd = -1;
    c->local_ephemeral_port = 0;
    if (pfd >= 0) close(pfd);
    if (notify_remote && rslot >= 1 && rslot <= PVP_MAX_SLOT) {
        pthread_mutex_unlock(&g_lock);
        send_relay_frame(rslot, PVP_PROTO_TCP_CLOSE, 0, cid, rport, NULL, 0);
        pthread_mutex_lock(&g_lock);
    }
}

void recomp_cpu_allow_all(void);

static void *tcp_pump_thread(void *unused) {
    (void)unused;
    recomp_cpu_allow_all();
    struct pollfd pfds[PVP_MAX_TCP_CONNS + 1];
    int slot_idx[PVP_MAX_TCP_CONNS + 1];
    uint8_t buf[8192];

    for (;;) {
        int nfds = 0;
        pthread_mutex_lock(&g_lock);
        if (g_wake_pipe[0] >= 0) {
            pfds[nfds].fd = g_wake_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            slot_idx[nfds++] = -1;
        }
        for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
            if (g_tcp[i].used && g_tcp[i].pump_fd >= 0) {
                pfds[nfds].fd = g_tcp[i].pump_fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                slot_idx[nfds++] = i;
            }
        }
        pthread_mutex_unlock(&g_lock);

        int rc = poll(pfds, (nfds_t)nfds, 1000);
        if (rc <= 0) continue;

        for (int k = 0; k < nfds; ++k) {
            if (!pfds[k].revents) continue;
            if (slot_idx[k] < 0) {
                uint8_t drain[32];
                while (read(g_wake_pipe[0], drain, sizeof(drain)) > 0) {}
                continue;
            }
            int idx = slot_idx[k];
            pthread_mutex_lock(&g_lock);
            VirtualTcp *c = &g_tcp[idx];
            if (!c->used || c->pump_fd != pfds[k].fd) {
                pthread_mutex_unlock(&g_lock);
                continue;
            }
            int fd = c->pump_fd;
            uint8_t rslot = c->remote_slot;
            uint16_t cid = c->conn_id;
            uint16_t rport = c->remote_port;
            pthread_mutex_unlock(&g_lock);

            ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
            if (n > 0) {
                send_relay_frame(rslot, PVP_PROTO_TCP_DATA, 0, cid, rport, buf, (size_t)n);
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                pthread_mutex_lock(&g_lock);
                if (g_tcp[idx].used && g_tcp[idx].pump_fd == fd)
                    close_tcp_slot_locked(&g_tcp[idx], true);
                pthread_mutex_unlock(&g_lock);
            }
        }
    }
    return NULL;
}

static void ensure_pump_started_locked(void) {
    if (g_pump_started) return;
    if (pipe2(g_wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        g_wake_pipe[0] = g_wake_pipe[1] = -1;
        return;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, tcp_pump_thread, NULL) == 0) {
        pthread_detach(th);
        g_pump_started = true;
    }
}

void pvp_tunnel_set_send_callback(PvpSendCallback cb) {
    pthread_mutex_lock(&g_lock);
    g_send_cb = cb;
    pthread_mutex_unlock(&g_lock);
}

void pvp_tunnel_set_slot(uint8_t slot) {
    if (slot > PVP_MAX_SLOT) slot = 0;
    pthread_mutex_lock(&g_lock);
    atomic_store_explicit(&g_local_slot, slot, memory_order_release);
    if (slot) {
        ensure_pump_started_locked();
        if (g_udp_inject_fd < 0)
            g_udp_inject_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    } else {
        for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i)
            close_tcp_slot_locked(&g_tcp[i], false);
    }
    pthread_mutex_unlock(&g_lock);
    wake_pump();
}

bool pvp_tunnel_is_active(void) {
    return atomic_load_explicit(&g_local_slot, memory_order_acquire) != 0;
}

uint8_t pvp_tunnel_local_slot(void) {
    return (uint8_t)atomic_load_explicit(&g_local_slot, memory_order_acquire);
}

uint32_t pvp_tunnel_local_ip_be(void) {
    uint8_t s = pvp_tunnel_local_slot();
    return s ? slot_to_ip_be(s) : 0u;
}

void pvp_tunnel_track_bind(int fd, int socktype, uint16_t port_host, uint32_t vip_be) {
    if (fd < 0) return;
    pthread_mutex_lock(&g_lock);
    int free_idx = -1;
    for (int i = 0; i < PVP_MAX_UDP_BINDS; ++i) {
        if (g_binds[i].fd == fd) { free_idx = i; break; }
        if (g_binds[i].fd <= 0 && free_idx < 0) free_idx = i;
    }
    if (free_idx >= 0) {
        g_binds[free_idx] = (BoundSocket){ fd, socktype, port_host, vip_be };
    }
    pthread_mutex_unlock(&g_lock);
}

void pvp_tunnel_untrack_fd(int fd) {
    if (fd < 0) return;
    bool woke = false;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < PVP_MAX_UDP_BINDS; ++i) {
        if (g_binds[i].fd == fd) g_binds[i] = (BoundSocket){0};
    }
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (g_tcp[i].used && g_tcp[i].guest_fd == fd) {
            close_tcp_slot_locked(&g_tcp[i], true);
            woke = true;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (woke) wake_pump();
}

static uint16_t socket_local_port(int fd) {
    struct sockaddr_in sin;
    socklen_t len = sizeof(sin);
    if (getsockname(fd, (struct sockaddr *)&sin, &len) == 0 && sin.sin_family == AF_INET)
        return ntohs(sin.sin_port);
    return 0;
}

bool pvp_tunnel_udp_send(int fd, const struct sockaddr *dst, socklen_t dst_len,
                         const struct iovec *iov, int iovcnt, bool *virtual_only) {
    if (virtual_only) *virtual_only = false;
    if (!pvp_tunnel_is_active() || !dst || dst_len < (socklen_t)sizeof(struct sockaddr_in))
        return false;
    if (dst->sa_family != AF_INET) return false;
    const struct sockaddr_in *sin = (const struct sockaddr_in *)dst;
    uint32_t ip_h = ntohl(sin->sin_addr.s_addr);
    uint8_t dst_slot = 0;
    bool v_only = false;
    if (ip_h == 0xFFFFFFFFu) {
        dst_slot = 0;
        v_only = false; // also let normal LAN broadcast work
    } else if ((ip_h & 0xFFFFFF00u) == 0x0AF00000u) {
        uint8_t last = (uint8_t)(ip_h & 0xFFu);
        if (last == 255u) dst_slot = 0;
        else if (last >= 1u && last <= PVP_MAX_SLOT) dst_slot = last;
        else return false;
        v_only = true;
    } else {
        return false;
    }

    size_t payload_len = 0;
    for (int i = 0; i < iovcnt; ++i) payload_len += iov[i].iov_len;
    if (payload_len + PVP_HEADER_BYTES > PVP_MAX_FRAME) return false;

    uint8_t stack_buf[2048];
    uint8_t *payload = payload_len <= sizeof(stack_buf) ? stack_buf : malloc(payload_len);
    if (!payload && payload_len) return false;
    size_t pos = 0;
    for (int i = 0; i < iovcnt; ++i) {
        if (iov[i].iov_len) {
            memcpy(payload + pos, iov[i].iov_base, iov[i].iov_len);
            pos += iov[i].iov_len;
        }
    }
    uint16_t src_port = socket_local_port(fd);
    uint16_t dst_port = ntohs(sin->sin_port);
    // Throttle identical UDP broadcast discovery beacons over the WAN relay
    // (local LAN still receives every broadcast) to avoid burning relay quota.
    bool send_now = true;
    if (dst_slot == 0) {
        int64_t now = pvp_now_ms();
        uint32_t h = pvp_fnv1a(payload, payload_len);
        pthread_mutex_lock(&g_lock);
        if (dst_port == g_last_bcast_port && h == g_last_bcast_hash && (now - g_last_bcast_ms) < 3500LL) {
            send_now = false;
        } else {
            g_last_bcast_port = dst_port;
            g_last_bcast_hash = h;
            g_last_bcast_ms = now;
        }
        pthread_mutex_unlock(&g_lock);
    }
    if (send_now) {
        send_relay_frame(dst_slot, PVP_PROTO_UDP, 0, src_port, dst_port, payload, payload_len);
    }
    if (payload != stack_buf) free(payload);
    if (virtual_only) *virtual_only = v_only;
    return true;
}

ssize_t pvp_tunnel_udp_unwrap(const struct iovec *iov, int iovcnt, ssize_t received,
                              struct sockaddr_storage *addr, socklen_t *addr_len) {
    if (received < 8 || !addr || addr->ss_family != AF_INET) return received;
    const struct sockaddr_in *sin = (const struct sockaddr_in *)addr;
    if (ntohl(sin->sin_addr.s_addr) != INADDR_LOOPBACK) return received;
    if (iovcnt <= 0 || !iov[0].iov_base || iov[0].iov_len < 8) return received;

    uint8_t hdr[8];
    memcpy(hdr, iov[0].iov_base, 8);
    uint32_t magic;
    memcpy(&magic, hdr, 4);
    if (magic != PVP_LOOPBACK_MAGIC) return received;

    uint8_t src_slot = hdr[4];
    uint16_t src_port = (uint16_t)(((uint16_t)hdr[6] << 8) | hdr[7]);
    if (src_slot < 1 || src_slot > PVP_MAX_SLOT) return received;

    // Shift payload down by 8 bytes across the iovec list.
    ssize_t new_len = received - 8;
    if (iovcnt == 1) {
        if (new_len > 0) memmove(iov[0].iov_base, (uint8_t *)iov[0].iov_base + 8, (size_t)new_len);
    } else {
        uint8_t *tmp = malloc((size_t)received);
        if (tmp) {
            size_t copied = 0;
            for (int i = 0; i < iovcnt && copied < (size_t)received; ++i) {
                size_t take = iov[i].iov_len;
                if (copied + take > (size_t)received) take = (size_t)received - copied;
                memcpy(tmp + copied, iov[i].iov_base, take);
                copied += take;
            }
            size_t out = 0;
            for (int i = 0; i < iovcnt && out < (size_t)new_len; ++i) {
                size_t put = iov[i].iov_len;
                if (out + put > (size_t)new_len) put = (size_t)new_len - out;
                memcpy(iov[i].iov_base, tmp + 8 + out, put);
                out += put;
            }
            free(tmp);
        }
    }

    struct sockaddr_in vaddr = {0};
    vaddr.sin_family = AF_INET;
    vaddr.sin_addr.s_addr = slot_to_ip_be(src_slot);
    vaddr.sin_port = htons(src_port);
    memcpy(addr, &vaddr, sizeof(vaddr));
    if (addr_len) *addr_len = sizeof(vaddr);
    return new_len;
}

static void inject_udp_datagram(uint8_t src_slot, uint16_t src_port, uint16_t dst_port,
                                const uint8_t *payload, size_t payload_len) {
    uint16_t target_ports[PVP_MAX_UDP_BINDS];
    int target_count = 0;
    pthread_mutex_lock(&g_lock);
    int sfd = g_udp_inject_fd;
    for (int i = 0; i < PVP_MAX_UDP_BINDS; ++i) {
        if (g_binds[i].fd <= 0 || g_binds[i].socktype != SOCK_DGRAM) continue;
        uint16_t p = g_binds[i].port_host ? g_binds[i].port_host : socket_local_port(g_binds[i].fd);
        if (p == dst_port && p != 0) {
            bool dup = false;
            for (int j = 0; j < target_count; ++j) if (target_ports[j] == p) dup = true;
            if (!dup) target_ports[target_count++] = p;
        }
    }
    pthread_mutex_unlock(&g_lock);

    if (sfd < 0) return;
    if (target_count == 0 && dst_port != 0) target_ports[target_count++] = dst_port;

    uint8_t stack_buf[2048];
    size_t total = 8 + payload_len;
    uint8_t *buf = total <= sizeof(stack_buf) ? stack_buf : malloc(total);
    if (!buf) return;
    uint32_t magic = PVP_LOOPBACK_MAGIC;
    memcpy(buf, &magic, 4);
    buf[4] = src_slot;
    buf[5] = 0;
    buf[6] = (uint8_t)(src_port >> 8);
    buf[7] = (uint8_t)(src_port & 0xFFu);
    if (payload_len) memcpy(buf + 8, payload, payload_len);

    for (int i = 0; i < target_count; ++i) {
        struct sockaddr_in to = {0};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        to.sin_port = htons(target_ports[i]);
        ssize_t ignored = sendto(sfd, buf, total, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof(to));
        (void)ignored;
    }
    if (buf != stack_buf) free(buf);
}

int pvp_tunnel_tcp_connect(int fd, const struct sockaddr *dst, socklen_t dst_len, bool *handled) {
    if (handled) *handled = false;
    if (!pvp_tunnel_is_active() || !dst || dst_len < (socklen_t)sizeof(struct sockaddr_in))
        return 0;
    if (dst->sa_family != AF_INET) return 0;
    const struct sockaddr_in *sin = (const struct sockaddr_in *)dst;
    if (!is_virtual_subnet(sin->sin_addr.s_addr)) return 0;
    uint8_t dst_slot = (uint8_t)(ntohl(sin->sin_addr.s_addr) & 0xFFu);
    if (dst_slot < 1 || dst_slot > PVP_MAX_SLOT || dst_slot == pvp_tunnel_local_slot()) return 0;
    uint16_t dst_port = ntohs(sin->sin_port);

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
        *handled = true;
        return -1;
    }
    int old_flags = fcntl(fd, F_GETFL);
    if (old_flags >= 0 && (old_flags & O_NONBLOCK))
        fcntl(sv[0], F_SETFL, O_NONBLOCK);
    fcntl(sv[1], F_SETFL, O_NONBLOCK);
    if (dup2(sv[0], fd) < 0) {
        close(sv[0]);
        close(sv[1]);
        *handled = true;
        return -1;
    }
    close(sv[0]);

    uint16_t conn_id = 0;
    int slot = -1;
    pthread_mutex_lock(&g_lock);
    ensure_pump_started_locked();
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (!g_tcp[i].used) { slot = i; break; }
    }
    if (slot >= 0) {
        conn_id = ++g_next_conn_id;
        if (conn_id < 1000) conn_id = g_next_conn_id = 1000;
        g_tcp[slot] = (VirtualTcp){
            .used = true,
            .outbound = true,
            .remote_slot = dst_slot,
            .conn_id = conn_id,
            .remote_port = dst_port,
            .guest_fd = fd,
            .pump_fd = sv[1],
            .local_ephemeral_port = 0,
        };
    }
    pthread_mutex_unlock(&g_lock);

    if (slot < 0) {
        close(sv[1]);
        errno = ENOBUFS;
        *handled = true;
        return -1;
    }
    wake_pump();
    send_relay_frame(dst_slot, PVP_PROTO_TCP_OPEN, 0, conn_id, dst_port, NULL, 0);
    *handled = true;
    return 0;
}

static void handle_tcp_open(uint8_t src_slot, uint16_t conn_id, uint16_t dst_port) {
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(dst_port);
    if (connect(s, (struct sockaddr *)&to, sizeof(to)) != 0) {
        close(s);
        send_relay_frame(src_slot, PVP_PROTO_TCP_CLOSE, 0, conn_id, dst_port, NULL, 0);
        return;
    }
    uint16_t eph = socket_local_port(s);
    fcntl(s, F_SETFL, O_NONBLOCK);

    int slot = -1;
    pthread_mutex_lock(&g_lock);
    ensure_pump_started_locked();
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (!g_tcp[i].used) { slot = i; break; }
    }
    if (slot >= 0) {
        g_tcp[slot] = (VirtualTcp){
            .used = true,
            .outbound = false,
            .remote_slot = src_slot,
            .conn_id = conn_id,
            .remote_port = dst_port,
            .guest_fd = -1,
            .pump_fd = s,
            .local_ephemeral_port = eph,
        };
    }
    pthread_mutex_unlock(&g_lock);
    if (slot < 0) {
        close(s);
        send_relay_frame(src_slot, PVP_PROTO_TCP_CLOSE, 0, conn_id, dst_port, NULL, 0);
        return;
    }
    wake_pump();
}

static void handle_tcp_data(uint8_t src_slot, uint16_t conn_id,
                            const uint8_t *payload, size_t len) {
    int pfd = -1;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (g_tcp[i].used && g_tcp[i].remote_slot == src_slot && g_tcp[i].conn_id == conn_id) {
            pfd = g_tcp[i].pump_fd;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (pfd < 0 || !len) return;

    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(pfd, payload + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) sent += (size_t)n;
        else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = { .fd = pfd, .events = POLLOUT };
            if (poll(&p, 1, 200) <= 0) break;
        } else {
            break;
        }
    }
}

static void handle_tcp_close(uint8_t src_slot, uint16_t conn_id) {
    bool woke = false;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (g_tcp[i].used && g_tcp[i].remote_slot == src_slot && g_tcp[i].conn_id == conn_id) {
            close_tcp_slot_locked(&g_tcp[i], false);
            woke = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (woke) wake_pump();
}

void pvp_tunnel_on_packet(const uint8_t *frame, size_t len) {
    if (!pvp_tunnel_is_active() || !frame || len < PVP_HEADER_BYTES) return;
    uint8_t src_slot = frame[1];
    uint8_t proto = frame[2];
    uint16_t src_port = (uint16_t)(((uint16_t)frame[4] << 8) | frame[5]);
    uint16_t dst_port = (uint16_t)(((uint16_t)frame[6] << 8) | frame[7]);
    const uint8_t *payload = frame + PVP_HEADER_BYTES;
    size_t payload_len = len - PVP_HEADER_BYTES;
    if (src_slot < 1 || src_slot > PVP_MAX_SLOT || src_slot == pvp_tunnel_local_slot()) return;

    switch (proto) {
    case PVP_PROTO_UDP:
        inject_udp_datagram(src_slot, src_port, dst_port, payload, payload_len);
        break;
    case PVP_PROTO_TCP_OPEN:
        handle_tcp_open(src_slot, src_port, dst_port);
        break;
    case PVP_PROTO_TCP_DATA:
        handle_tcp_data(src_slot, src_port, payload, payload_len);
        break;
    case PVP_PROTO_TCP_CLOSE:
        handle_tcp_close(src_slot, src_port);
        break;
    default:
        break;
    }
}

bool pvp_tunnel_override_peer(int fd, struct sockaddr_storage *addr, socklen_t *addr_len) {
    if (!pvp_tunnel_is_active() || !addr || !addr_len) return false;
    pthread_mutex_lock(&g_lock);
    // Outbound virtual TCP (AF_UNIX socketpair)
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (g_tcp[i].used && g_tcp[i].outbound && g_tcp[i].guest_fd == fd) {
            struct sockaddr_in v = {0};
            v.sin_family = AF_INET;
            v.sin_addr.s_addr = slot_to_ip_be(g_tcp[i].remote_slot);
            v.sin_port = htons(g_tcp[i].remote_port);
            memcpy(addr, &v, sizeof(v));
            *addr_len = sizeof(v);
            pthread_mutex_unlock(&g_lock);
            return true;
        }
    }
    // Inbound virtual TCP accepted from 127.0.0.1:<local_ephemeral_port>
    if (addr->ss_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)addr;
        if (ntohl(sin->sin_addr.s_addr) == INADDR_LOOPBACK) {
            uint16_t peer_port = ntohs(sin->sin_port);
            for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
                if (g_tcp[i].used && !g_tcp[i].outbound && g_tcp[i].local_ephemeral_port == peer_port) {
                    struct sockaddr_in v = {0};
                    v.sin_family = AF_INET;
                    v.sin_addr.s_addr = slot_to_ip_be(g_tcp[i].remote_slot);
                    v.sin_port = htons(g_tcp[i].conn_id);
                    memcpy(addr, &v, sizeof(v));
                    *addr_len = sizeof(v);
                    pthread_mutex_unlock(&g_lock);
                    return true;
                }
            }
        }
    }
    pthread_mutex_unlock(&g_lock);
    return false;
}

bool pvp_tunnel_override_local(int fd, struct sockaddr_storage *addr, socklen_t *addr_len) {
    if (!pvp_tunnel_is_active() || !addr || !addr_len) return false;
    uint32_t vip = pvp_tunnel_local_ip_be();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < PVP_MAX_TCP_CONNS; ++i) {
        if (g_tcp[i].used && g_tcp[i].outbound && g_tcp[i].guest_fd == fd) {
            struct sockaddr_in v = {0};
            v.sin_family = AF_INET;
            v.sin_addr.s_addr = vip;
            v.sin_port = htons(g_tcp[i].conn_id);
            memcpy(addr, &v, sizeof(v));
            *addr_len = sizeof(v);
            pthread_mutex_unlock(&g_lock);
            return true;
        }
    }
    for (int i = 0; i < PVP_MAX_UDP_BINDS; ++i) {
        if (g_binds[i].fd == fd && g_binds[i].vip_be) {
            struct sockaddr_in v = {0};
            v.sin_family = AF_INET;
            v.sin_addr.s_addr = g_binds[i].vip_be;
            v.sin_port = htons(g_binds[i].port_host ? g_binds[i].port_host : socket_local_port(fd));
            memcpy(addr, &v, sizeof(v));
            *addr_len = sizeof(v);
            pthread_mutex_unlock(&g_lock);
            return true;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return false;
}
