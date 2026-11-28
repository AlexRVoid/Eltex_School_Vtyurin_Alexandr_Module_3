#ifndef NET_UDP_H
#define NET_UDP_H

#include <stddef.h>
#include <stdint.h>
#include <netinet/in.h>

typedef struct UdpChatNet{
    int sock_fd; // файловый дескриптор UDP-сокета
    struct sockaddr_in bcast_addr; // структура для хранения широковещательного адреса (IP и порт)
} UdpChatNet;

int udp_net_init(UdpChatNet *net, const char *bcast_ip, uint16_t port);
int udp_net_send(const UdpChatNet *net, const char *data, size_t len);
ssize_t udp_net_recv(const UdpChatNet *net, char *buf, size_t buf_size, struct sockaddr_in *src_addr);
void udp_net_close(UdpChatNet *net);

#endif /* NET_UDP_H */