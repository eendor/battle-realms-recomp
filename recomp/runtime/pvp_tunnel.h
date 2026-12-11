#ifndef RECOMP_PVP_TUNNEL_H
#define RECOMP_PVP_TUNNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/uio.h>

// Experimental Virtual-LAN (10.240.0.0/24) tunnel over the Java WebSocket relay.
// Off by default until the player creates or joins an Online PvP room.

typedef void (*PvpSendCallback)(const uint8_t *frame, size_t len);

void pvp_tunnel_set_send_callback(PvpSendCallback cb);
void pvp_tunnel_set_slot(uint8_t slot); // 1..250 enables; 0 disables
bool pvp_tunnel_is_active(void);
uint8_t pvp_tunnel_local_slot(void);
uint32_t pvp_tunnel_local_ip_be(void);  // network byte order (10.240.0.<slot>)

// Called by Java when a binary frame arrives from the Cloudflare WebSocket relay.
void pvp_tunnel_on_packet(const uint8_t *frame, size_t len);

// Winsock hooks (win32_winsock.c)
void pvp_tunnel_track_bind(int fd, int socktype, uint16_t port_host, uint32_t vip_be);
void pvp_tunnel_untrack_fd(int fd);

// Returns true if this sendto() was relayed; sets *virtual_only = true when
// the destination is inside 10.240.0.0/24 (skip OS sendmsg).
bool pvp_tunnel_udp_send(int fd, const struct sockaddr *dst, socklen_t dst_len,
                         const struct iovec *iov, int iovcnt, bool *virtual_only);

// Strips the internal loopback wrapper if this UDP datagram came from the relay
// and rewrites *addr to 10.240.0.<src_slot>:<src_port>. Returns new payload size
// or original size if not a relayed datagram.
ssize_t pvp_tunnel_udp_unwrap(const struct iovec *iov, int iovcnt, ssize_t received,
                              struct sockaddr_storage *addr, socklen_t *addr_len);

// Intercepts TCP connect() to 10.240.0.<1..8>:<port> by replacing fd with a
// local stream socketpair pumped over the relay. Sets *handled = true if virtual.
int pvp_tunnel_tcp_connect(int fd, const struct sockaddr *dst, socklen_t dst_len, bool *handled);

// Rewrites peer/local addresses for virtual TCP sockets (accept, getpeername, getsockname).
bool pvp_tunnel_override_peer(int fd, struct sockaddr_storage *addr, socklen_t *addr_len);
bool pvp_tunnel_override_local(int fd, struct sockaddr_storage *addr, socklen_t *addr_len);

#endif
