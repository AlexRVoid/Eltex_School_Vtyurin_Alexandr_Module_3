#ifndef RAW_UDP_H
#define RAW_UDP_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

/* Декодированная входящая UDP-датаграмма, извлечённая из сырого IPv4-пакета */
typedef struct RawUdpDatagram{
    uint32_t src_ip_net;              /* IPv4 отправителя в сетевом порядке байтов */
    uint16_t src_port;                /* UDP-порт отправителя в хостовом порядке байтов */
    uint16_t dst_port;                /* UDP-порт получателя в хостовом порядке байтов */
    uint8_t  pkt_type;                /* Тип пакета (PKT_DATA или PKT_CLOSE) */
    char     payload[MAX_REPLY_LEN];  /* Текстовая нагрузка (null-terminated) */
} RawUdpDatagram;

int raw_udp_open(void);
int raw_udp_send(int raw_fd, uint16_t src_port, uint32_t dst_ip_net, uint16_t dst_port,
                 uint8_t pkt_type, const void *payload, size_t payload_len);
/* Возвращает: 1 — пакет для expected_dst_port, 0 — чужой пакет,
 * -2 — очередь сокета пуста (EAGAIN), -1 — ошибка или EINTR */
int raw_udp_recv(int raw_fd, uint16_t expected_dst_port, RawUdpDatagram *out_dgram);
#endif /* RAW_UDP_H */