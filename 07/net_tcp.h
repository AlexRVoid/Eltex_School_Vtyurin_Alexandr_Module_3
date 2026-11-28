#ifndef NET_TCP_H
#define NET_TCP_H

#include <stddef.h>
#include <stdint.h>

int tcp_ignore_sigpipe(void);
int tcp_server_listen(uint16_t port, int backlog);
int tcp_client_connect(const char *server_ip, uint16_t port);

int tcp_send_frame(int fd, uint8_t type, const void *payload, uint32_t payload_len);
int tcp_recv_frame(int fd, uint8_t *out_type, void *payload_buf, uint32_t max_buf, uint32_t *out_len);

#endif /* NET_TCP_H */