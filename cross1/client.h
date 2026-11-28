#ifndef CLIENT_H
#define CLIENT_H

#include <stdint.h>

int client_run(const char *server_ip, uint16_t server_port, uint16_t local_port);

#endif /* CLIENT_H */