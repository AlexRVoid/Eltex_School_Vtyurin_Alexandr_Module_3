#ifndef CHAT_H
#define CHAT_H

#include "net_udp.h"

int chat_run(const UdpChatNet *net, const char *nickname);

#endif /* CHAT_H */