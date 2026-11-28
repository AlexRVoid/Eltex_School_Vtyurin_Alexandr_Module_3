#ifndef CLIENT_TABLE_H
#define CLIENT_TABLE_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

/* Узел односвязного списка в корзине хеш-таблицы */
typedef struct ClientNode {
    uint32_t           ip_net;     /* IPv4-адрес клиента (сетевой порядок байтов) */
    uint16_t           port;       /* UDP-порт клиента (хостовый порядок байтов) */
    uint64_t           msg_count;  /* Порядковый счётчик сообщений клиента */
    struct ClientNode *next;
} ClientNode;

typedef struct ClientTable{
    ClientNode *buckets[CLIENT_HASH_BUCKETS];
    size_t      active_clients;
} ClientTable;

void client_table_init(ClientTable *tbl);
int  client_table_next_seq(ClientTable *tbl, uint32_t ip_net, uint16_t port, uint64_t *out_seq);
int  client_table_remove(ClientTable *tbl, uint32_t ip_net, uint16_t port);
void client_table_free(ClientTable *tbl);

#endif /* CLIENT_TABLE_H */