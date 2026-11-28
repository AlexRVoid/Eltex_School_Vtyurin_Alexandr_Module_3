#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "protocol.h"
#include "server.h"
#include "client.h"

static void print_help(const char *prog_name) {
    printf("Использование:\n");
    printf("  Режим сервера: %s -s [-p порт]\n", prog_name);
    printf("  Режим клиента: %s -c [-a ip_сервера] [-p порт] [-n ник]\n", prog_name);
    printf("Параметры:\n");
    printf("  -s           Запустить сервер (epoll)\n");
    printf("  -c           Запустить клиент (poll)\n");
    printf("  -a <ip>      IPv4-адрес сервера (по умолчанию %s)\n", DEFAULT_SERVER_IP);
    printf("  -p <порт>    TCP-порт (%u-%u, по умолчанию %u)\n",
           MIN_USER_PORT, MAX_USER_PORT, DEFAULT_PORT);
    printf("  -n <ник>     Имя участника в чате (по умолчанию user_<PID>)\n");
    printf("  -h           Показать справку\n");
}

int main(int argc, char *argv[]) {
    int opt;
    char mode = 0;
    const char *server_ip = DEFAULT_SERVER_IP;
    uint16_t port = DEFAULT_PORT;

    char nickname[MAX_NICK_LEN];
    snprintf(nickname, sizeof(nickname), "user_%d", (int)getpid());

    while ((opt = getopt(argc, argv, "sca:p:n:h")) != -1) {
        switch (opt) {
            case 's':
            case 'c':
                if (mode != 0) {
                    fprintf(stderr, "Ошибка: укажите только один режим (-s или -c).\n");
                    return 1;
                }
                mode = (char)opt;
                break;

            case 'a':
                server_ip = optarg;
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

            case 'n':
                if (optarg[0] == '\0' || strlen(optarg) >= MAX_NICK_LEN) {
                    fprintf(stderr, "Ошибка: ник должен быть длиной 1-%d символов.\n",
                            MAX_NICK_LEN - 1);
                    return 1;
                }
                snprintf(nickname, sizeof(nickname), "%s", optarg);
                break;

            case 'h':
                print_help(argv[0]);
                return 0;

            default:
                print_help(argv[0]);
                return 1;
        }
    }

    if (mode == 0) {
        fprintf(stderr, "Ошибка: не выбран режим работы (-s или -c).\n");
        print_help(argv[0]);
        return 1;
    }

    if (mode == 's') {
        return server_run(port) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    return client_run(server_ip, port, nickname) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}