#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define DEFAULT_PORT       51000U
#define MIN_USER_PORT      49152U
#define MAX_USER_PORT      65535U

#define DEFAULT_BCAST_IP   "255.255.255.255"

#define MAX_NICK_LEN       32
#define MAX_TEXT_LEN       512
#define MAX_PACKET_LEN     640

/* Типы широковещательных пакетов прикладного протокола */
#define PKT_TYPE_JOIN      "JOIN"
#define PKT_TYPE_MSG       "MSG"
#define PKT_TYPE_LEAVE     "LEAVE"

#endif /* PROTOCOL_H */