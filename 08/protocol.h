#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define DEFAULT_CHAT_PORT   51000U
#define DNS_PORT            53U
#define MAX_PACKET_LEN      640U
#define MAX_RAW_FRAME_SIZE  65536U
#define MAX_SUMMARY_LEN     256
#define DEFAULT_REPORT_FILE "udp_capture_report.txt"

/* Режимы фильтрации перехватываемых UDP-сегментов */
typedef enum FilterMode{
    FILTER_CHAT_TASK6 = 1, /* Сообщения группового UDP-чата из Задания 6 */
    FILTER_DNS        = 2, /* Пакеты протокола DNS поверх UDP (порт 53) */
    FILTER_ALL_UDP    = 3  /* Все UDP-сегменты (или фильтр по заданному порту) */
} FilterMode;

/* Запись об одном перехваченном UDP-сегменте */
typedef struct CapturedPacket{
    size_t   index;                  /* Порядковый номер захваченного пакета */
    double   rel_time_sec;           /* Время с момента начала захвата (в секундах) */
    uint8_t  src_mac[6];             /* MAC-адрес отправителя (L2) */
    uint8_t  dst_mac[6];             /* MAC-адрес получателя (L2) */
    char     src_ip[16];             /* IPv4-адрес отправителя (L3) */
    char     dst_ip[16];             /* IPv4-адрес получателя (L3) */
    uint16_t src_port;               /* UDP-порт отправителя (L4) */
    uint16_t dst_port;               /* UDP-порт получателя (L4) */
    uint16_t udp_len;                /* Полная длина UDP-сегмента (заголовок + данные) */
    char     info[MAX_SUMMARY_LEN];  /* Декодированное содержимое / протокол */
} CapturedPacket;

/* Динамический массив собранных пакетов */
typedef struct CaptureList{
    CapturedPacket *items;
    size_t          count;
    size_t          capacity;
} CaptureList;

/* Портативное чтение 16-битного числа в сетевом порядке байтов (Big-Endian) */
static inline uint16_t read_be16(const uint8_t *ptr) {
    return (uint16_t)(((uint16_t)ptr[0] << 8) | (uint16_t)ptr[1]);
}

#endif /* PROTOCOL_H */