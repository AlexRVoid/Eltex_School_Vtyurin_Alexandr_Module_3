#ifndef INIT_QUEUE_H
#define INIT_QUEUE_H

#include <mqueue.h>
#include "protocol.h"

typedef struct ChatQueues{
    mqd_t rx_mq;
    mqd_t tx_mq;
    int is_creator;
    char q1_name[MAX_QUEUE_NAME];
    char q2_name[MAX_QUEUE_NAME];
} ChatQueues;

int mq_init(ChatQueues *q, const char *base_name);
void mq_cleanup(ChatQueues *q);

#endif // INIT_QUEUE_H