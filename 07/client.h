#ifndef CLIENT_H
#define CLIENT_H

#include <stdint.h>

int client_run(const char *server_ip, uint16_t port, const char *nickname);

#endif /* CLIENT_H */