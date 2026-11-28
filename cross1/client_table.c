#include "client_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* вычисляет индекс корзины в массиве buckets по паре (ip_net, port) */
static size_t hash_endpoint(uint32_t ip_net, uint16_t port) {
    /* Мультипликативный хеш Кнута по составному ключу (IPv4 + порт) */
    uint32_t h = ip_net ^ ((uint32_t)port * 2654435761U);
    h ^= (h >> 16);
    return (size_t)(h % CLIENT_HASH_BUCKETS);
}

/* инициализирует пустую хеш-таблицу, зануляя массив указателей buckets и счётчик active_clients */
void client_table_init(ClientTable *tbl) {
    if (tbl != NULL) {
        memset(tbl, 0, sizeof(*tbl));
    }
}

/* находит клиента по (ip_net, port), увеличивает его счётчик на 1 (или создаёт новую запись со счётчиком 1) и возвращает актуальный номер в *out_seq */
int client_table_next_seq(ClientTable *tbl, uint32_t ip_net, uint16_t port, uint64_t *out_seq) {
    if (tbl == NULL || out_seq == NULL) {
        return -1;
    }

    size_t idx = hash_endpoint(ip_net, port);
    ClientNode *curr = tbl->buckets[idx];

    /* 1. Ищем клиента в цепочке по паре (ip_net, port) */
    while (curr != NULL) {
        if (curr->ip_net == ip_net && curr->port == port) {
            curr->msg_count++; //Прибовление счётчика сообщений если нашло предыдушие отправлния от подключённого пользователся 
            *out_seq = curr->msg_count;
            return 0;
        }
        curr = curr->next;
    }

    /* 2. Новый клиент (или повторное подключение после сброса) — создаём узел со счётчиком 1 */
    ClientNode *node = (ClientNode *)malloc(sizeof(ClientNode));
    if (node == NULL) {
        perror("client_table: malloc");
        return -1;
    }

    node->ip_net    = ip_net;
    node->port      = port;
    node->msg_count = 1;
    node->next      = tbl->buckets[idx];

    tbl->buckets[idx] = node;
    tbl->active_clients++;
    *out_seq = 1;
    return 0;
}

/* удаляет запись о клиенте при получении PKT_CLOSE, сбрасывая его историю. */
int client_table_remove(ClientTable *tbl, uint32_t ip_net, uint16_t port) {
    if (tbl == NULL) {
        return 0;
    }

    size_t idx = hash_endpoint(ip_net, port);
    ClientNode *curr = tbl->buckets[idx];
    ClientNode *prev = NULL;

    while (curr != NULL) {
        if (curr->ip_net == ip_net && curr->port == port) {
            if (prev == NULL) {
                tbl->buckets[idx] = curr->next;
            } else {
                prev->next = curr->next;
            }
            free(curr);
            tbl->active_clients--;
            return 1;
        }
        prev = curr;
        curr = curr->next;
    }

    return 0;
}

/* полностью освобождает динамическую память всех узлов */
void client_table_free(ClientTable *tbl) {
    if (tbl == NULL) {
        return;
    }

    for (size_t i = 0; i < CLIENT_HASH_BUCKETS; i++) {
        ClientNode *curr = tbl->buckets[i];
        while (curr != NULL) {
            ClientNode *next = curr->next;
            free(curr);
            curr = next;
        }
        tbl->buckets[i] = NULL;
    }
    tbl->active_clients = 0;
}