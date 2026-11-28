#ifndef RAW_SNIFFER_H
#define RAW_SNIFFER_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

typedef struct {
    FilterMode  mode;
    uint16_t    chat_port;    /* Порт чата из Задания 6 (по умолчанию 51000) */
    uint16_t    custom_port;  /* Опциональный порт для FILTER_ALL_UDP (0 = все порты) */
    size_t      max_packets;  /* Лимит пакетов (0 = без ограничения, до Ctrl+C) */
    const char *iface_name;   /* Имя сетевого интерфейса (NULL = все интерфейсы) */
} SnifferConfig;

void capture_list_init(CaptureList *list);
void capture_list_free(CaptureList *list);

int sniffer_run(const SnifferConfig *cfg, CaptureList *out_list);

#endif /* RAW_SNIFFER_H */