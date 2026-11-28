#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "protocol.h"
#include "net_udp.h"
#include "chat.h"

static void print_help(const char *prog_name) {
    printf("Использование: %s [-n ник] [-b broadcast_ip] [-p порт] [-h]\n", prog_name);
    printf("  -n <ник>    Имя участника в чате (без запятых, по умолчанию user_<PID>)\n");
    printf("  -b <ip>     Широковещательный адрес сети (по умолчанию %s)\n", DEFAULT_BCAST_IP);
    printf("  -p <порт>   UDP-порт чата (%u-%u, по умолчанию %u)\n",
           MIN_USER_PORT, MAX_USER_PORT, DEFAULT_PORT);
    printf("  -h          Показать справку\n");
}

int main(int argc, char *argv[]) {
    int opt;
    const char *bcast_ip = DEFAULT_BCAST_IP;
    uint16_t port = DEFAULT_PORT;

    char nickname[MAX_NICK_LEN];
    snprintf(nickname, sizeof(nickname), "user_%d", (int)getpid());

    while ((opt = getopt(argc, argv, "n:b:p:h")) != -1) {
        switch (opt) {
            case 'n':
                if (optarg[0] == '\0' || strlen(optarg) >= MAX_NICK_LEN || strchr(optarg, ',') != NULL) {
                    fprintf(stderr, "Ошибка: ник должен быть длиной 1-%d символов и без запятых.\n",
                            MAX_NICK_LEN - 1);
                    return 1;
                }
                strncpy(nickname, optarg, MAX_NICK_LEN - 1);
                nickname[MAX_NICK_LEN - 1] = '\0';
                break;

            case 'b':
                bcast_ip = optarg;
                break;

            case 'p': {
                char *endptr = NULL;
                unsigned long val = strtoul(optarg, &endptr, 10);
                if (endptr == optarg || *endptr != '\0' || val < MIN_USER_PORT || val > MAX_USER_PORT) {
                    fprintf(stderr, "Ошибка: порт должен быть в диапазоне %u-%u.\n",
                            MIN_USER_PORT, MAX_USER_PORT);
                    return 1;
                }
                port = (uint16_t)val;
                break;
            }

            case 'h':
                print_help(argv[0]);
                return 0;

            default:
                print_help(argv[0]);
                return 1;
        }
    }

    UdpChatNet net;
    if (udp_net_init(&net, bcast_ip, port) == -1) {
        return EXIT_FAILURE;
    }

    int status = chat_run(&net, nickname);

    udp_net_close(&net);
    return status == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}