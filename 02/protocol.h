#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <sys/types.h>

#define FTOK_PATH "/tmp"
#define FTOK_PROJ_ID 'B'

#define MAX_TOPIC_LEN   64
#define MAX_PAYLOAD_LEN 256
#define MAX_MSG_TEXT    512

#define BROKER_MTYPE    1L

typedef struct MsgPacket{
    long mtype;
    char mtext[MAX_MSG_TEXT];
} MsgPacket;

#endif /* PROTOCOL_H */