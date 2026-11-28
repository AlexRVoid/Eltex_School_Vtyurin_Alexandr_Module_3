#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define DEFAULT_SERVER_IP  "127.0.0.1"
#define DEFAULT_PORT       51000U
#define MIN_USER_PORT      49152U
#define MAX_USER_PORT      65535U

#define MAX_CLIENTS        64
#define MAX_NICK_LEN       32
#define MAX_FILENAME_LEN   128
#define MAX_TEXT_LEN       512
#define FILE_CHUNK_SIZE    4096U

/* Максимальный размер полезной нагрузки одного TCP-фрейма */
#define MAX_PAYLOAD_SIZE   4352U

/* Типы пакетов прикладного протокола поверх TCP */
enum PacketType {
    PKT_JOIN       = 1, /* Регистрация участника в чате */
    PKT_MSG        = 2, /* Текстовое сообщение */
    PKT_LEAVE      = 3, /* Уведомление о выходе участника */
    PKT_FILE_BEGIN = 4, /* Метаданные передаваемого файла (имя, размер) */
    PKT_FILE_CHUNK = 5, /* Очередной блок байтов файла */
    PKT_FILE_END   = 6  /* Завершение передачи файла */
};

/* Фиксированный 8-байтный заголовок фрейма (решает проблему склейки потоков TCP) */
typedef struct {
    uint8_t  type;        /* Значение из enum PacketType */
    uint8_t  reserved[3]; /* Явное выравнивание до 8 байт */
    uint32_t payload_len; /* Длина полезной нагрузки в сетевом порядке байтов (Big-Endian) */
} PacketHeader;

/* Портативные функции упаковки/распаковки целых чисел в Big-Endian */
static inline void pack_u32(uint8_t *dst, uint32_t val) {
    dst[0] = (uint8_t)((val >> 24) & 0xFFU);
    dst[1] = (uint8_t)((val >> 16) & 0xFFU);
    dst[2] = (uint8_t)((val >>  8) & 0xFFU);
    dst[3] = (uint8_t)( val        & 0xFFU);
}

static inline uint32_t unpack_u32(const uint8_t *src) {
    return ((uint32_t)src[0] << 24) |
           ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] <<  8) |
           ((uint32_t)src[3]);
}

static inline void pack_u64(uint8_t *dst, uint64_t val) {
    dst[0] = (uint8_t)((val >> 56) & 0xFFU);
    dst[1] = (uint8_t)((val >> 48) & 0xFFU);
    dst[2] = (uint8_t)((val >> 40) & 0xFFU);
    dst[3] = (uint8_t)((val >> 32) & 0xFFU);
    dst[4] = (uint8_t)((val >> 24) & 0xFFU);
    dst[5] = (uint8_t)((val >> 16) & 0xFFU);
    dst[6] = (uint8_t)((val >>  8) & 0xFFU);
    dst[7] = (uint8_t)( val        & 0xFFU);
}

static inline uint64_t unpack_u64(const uint8_t *src) {
    return ((uint64_t)src[0] << 56) |
           ((uint64_t)src[1] << 48) |
           ((uint64_t)src[2] << 40) |
           ((uint64_t)src[3] << 32) |
           ((uint64_t)src[4] << 24) |
           ((uint64_t)src[5] << 16) |
           ((uint64_t)src[6] <<  8) |
           ((uint64_t)src[7]);
}

#endif /* PROTOCOL_H */