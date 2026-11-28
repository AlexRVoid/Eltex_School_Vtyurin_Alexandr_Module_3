#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define DEFAULT_SERVER_IP    "127.0.0.1"
#define DEFAULT_SERVER_PORT  51000U
#define MIN_USER_PORT        49152U
#define MAX_USER_PORT        65535U

#define MAX_TEXT_LEN         512U
#define MAX_REPLY_LEN        544U
#define MAX_RAW_BUF          2048U

/* Количество корзин в хеш-таблице клиентов (САОД) */
#define CLIENT_HASH_BUCKETS  64U

/* Типы пакетов прикладного уровня внутри полезной нагрузки UDP */
enum EchoPacketType {
    PKT_DATA  = 1, /* Обычное сообщение для эхо-ответа */
    PKT_CLOSE = 2  /* Уведомление о штатном завершении работы клиента */
};

#endif /* PROTOCOL_H */