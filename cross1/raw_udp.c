#define _DEFAULT_SOURCE

#include "raw_udp.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <arpa/inet.h>

int raw_udp_open(void) {
    int fd = socket(AF_INET, SOCK_RAW, IPPROTO_UDP); // Открытие сокета
    if (fd == -1) {
        if (errno == EPERM || errno == EACCES) {
            fprintf(stderr, "Ошибка: для создания SOCK_RAW требуются права root (запустите через sudo).\n");
        } else {
            perror("raw_udp_open: socket");
        }
        return -1;
    }

    /* Переводим сокет в неблокирующий режим, чтобы вычитывать очередь до EAGAIN */
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        perror("raw_udp_open: fcntl O_NONBLOCK");
        close(fd);
        return -1;
    }

    return fd;
}

/* формирует UDP-сегмент с ручным 8-байтным заголовком и отправляет его через sendto() */
int raw_udp_send(int raw_fd, uint16_t src_port, uint32_t dst_ip_net, uint16_t dst_port,
                 uint8_t pkt_type, const void *payload, size_t payload_len) {
    if (raw_fd < 0) {
        return -1;
    }

    size_t udp_payload_len = 1U + payload_len; /* Длина полезной нагрузки UDP, 1 байт типа пакета + полезные данные */
    size_t total_len = sizeof(struct udphdr) + udp_payload_len; // полная длина UDP-сегмента

    if (total_len > MAX_RAW_BUF) { // роверяет, что total_len не превышает MAX_RAW_BUF
        fprintf(stderr, "Ошибка: превышен максимальный размер UDP-сегмента.\n");
        return -1;
    }

    uint8_t packet[MAX_RAW_BUF]; // буфер сборки пакета
    memset(packet, 0, total_len);

    /* Вручную заполняем только 8-байтный заголовок UDP (IPv4-заголовок достроит ядро) */
    struct udphdr *uh = (struct udphdr *)packet; // указатель на начало packet, интерпретируемый как структура заголовка UDP
    uh->source = htons(src_port);
    uh->dest   = htons(dst_port);
    uh->len    = htons((uint16_t)total_len);
    uh->check  = 0; /* По лекции: в Linux для UDP/IPv4 контрольная сумма 0 допустима */

    /* Сразу после заголовка UDP записываем тип пакета и данные */
    uint8_t *body = packet + sizeof(struct udphdr); // указатель на полезную нагрузку сразу после заголовка
    body[0] = pkt_type;
    if (payload_len > 0 && payload != NULL) {
        memcpy(body + 1, payload, payload_len);
    }

    struct sockaddr_in dst_addr; // адресная структура получателя для sendto()
    memset(&dst_addr, 0, sizeof(dst_addr));
    dst_addr.sin_family      = AF_INET;
    dst_addr.sin_addr.s_addr = dst_ip_net;
    dst_addr.sin_port        = htons(dst_port);

    ssize_t sent = sendto(raw_fd, packet, total_len, 0,
                          (const struct sockaddr *)&dst_addr, sizeof(dst_addr)); // передаёт сформированный пакет в ядро для отправки
    if (sent == -1) {
        return -1;
    }
    return 0;
}

/* ринимает сырые IPv4-пакеты из сокета, отфильтровывает чужой трафик по порту назначения и извлекает полезную нагрузку. */
int raw_udp_recv(int raw_fd, uint16_t expected_dst_port, RawUdpDatagram *out_dgram) {
    if (raw_fd < 0 || out_dgram == NULL) {
        return -1;
    }

    uint8_t buf[MAX_RAW_BUF];
    ssize_t n = recvfrom(raw_fd, buf, sizeof(buf), 0, NULL, NULL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return -2; /* Буфер сокета полностью вычитан */
        }
        return -1; /* EINTR или ошибка сокета */
    }

    if ((size_t)n < sizeof(struct iphdr) + sizeof(struct udphdr) + 1U) {
        return 0;
    }

    const struct iphdr *iph = (const struct iphdr *)buf;
    if (iph->version != 4 || iph->protocol != IPPROTO_UDP) {
        return 0;
    }

    size_t ip_hdr_len = (size_t)iph->ihl * 4U;
    if (ip_hdr_len < sizeof(struct iphdr) ||
        (size_t)n < ip_hdr_len + sizeof(struct udphdr) + 1U) {
        return 0;
    }

    const struct udphdr *uh = (const struct udphdr *)(buf + ip_hdr_len);
    uint16_t dst_port = ntohs(uh->dest);

    if (dst_port != expected_dst_port) {
        return 0; /* Чужой пакет */
    }

    uint16_t udp_len = ntohs(uh->len);
    if (udp_len < sizeof(struct udphdr) + 1U ||
        ip_hdr_len + (size_t)udp_len > (size_t)n) {
        return 0;
    }

    const uint8_t *udp_data = (const uint8_t *)uh + sizeof(struct udphdr);
    size_t text_len = (size_t)udp_len - sizeof(struct udphdr) - 1U;

    memset(out_dgram, 0, sizeof(*out_dgram));
    out_dgram->src_ip_net = iph->saddr;
    out_dgram->src_port   = ntohs(uh->source);
    out_dgram->dst_port   = dst_port;
    out_dgram->pkt_type   = udp_data[0];

    if (text_len > 0) {
        size_t copy_len = (text_len < MAX_REPLY_LEN - 1U) ? text_len : (MAX_REPLY_LEN - 1U);
        memcpy(out_dgram->payload, udp_data + 1, copy_len);
        out_dgram->payload[copy_len] = '\0';
    }

    return 1;
}