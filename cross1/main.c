#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>

#include "protocol.h"
#include "server.h"
#include "client.h"

static void print_help(const char *prog_name) {
    printf("Использование:\n");
    printf("  Сервер: sudo %s -s [-p порт_сервера]\n", prog_name);
    printf("  Клиент: sudo %s -c [-a ip_сервера] [-p порт_сервера] [-l локальный_порт]\n", prog_name);
    printf("Параметры:\n");
    printf("  -s           Запустить эхо-сервер на raw-сокетах\n");
    printf("  -c           Запустить эхо-клиент на raw-сокетах\n");
    printf("  -a <ip>      IPv4-адрес сервера (по умолчанию %s)\n", DEFAULT_SERVER_IP);
    printf("  -p <порт>    UDP-порт сервера (%u-%u, по умолчанию %u)\n",
           MIN_USER_PORT, MAX_USER_PORT, DEFAULT_SERVER_PORT);
    printf("  -l <порт>    Локальный UDP-порт клиента (%u-%u, по умолчанию авто по PID)\n",
           MIN_USER_PORT, MAX_USER_PORT);
    printf("  -h           Показать справку\n");
}

/* вычисляет локальный UDP-порт клиента по умолчанию, если пользователь не задал его явно через ключ -l */
static uint16_t generate_default_client_port(uint16_t server_port) {
    uint16_t span = (uint16_t)(MAX_USER_PORT - MIN_USER_PORT + 1U); // Диапазон пользовательских портов
    uint16_t port = (uint16_t)(MIN_USER_PORT + ((uint16_t)getpid() % span));
    if (port == server_port) {
        port = (port < MAX_USER_PORT) ? (uint16_t)(port + 1U) : (uint16_t)MIN_USER_PORT;
    }
    return port;
}

int main(int argc, char *argv[]) {
    int opt;
    char mode = 0;
    const char *server_ip = DEFAULT_SERVER_IP; // Дефолтный ip сервера
    uint16_t server_port = DEFAULT_SERVER_PORT; // Дефолтный порт сервера 
    uint16_t local_port  = 0;

    while ((opt = getopt(argc, argv, "sca:p:l:h")) != -1) {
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
                    fprintf(stderr, "Ошибка: порт сервера должен быть в диапазоне %u-%u.\n",
                            MIN_USER_PORT, MAX_USER_PORT);
                    return 1;
                }
                server_port = (uint16_t)val;
                break;
            }

            case 'l': {
                char *endptr = NULL;
                unsigned long val = strtoul(optarg, &endptr, 10);
                if (endptr == optarg || *endptr != '\0' || val < MIN_USER_PORT || val > MAX_USER_PORT) {
                    fprintf(stderr, "Ошибка: локальный порт клиента должен быть в диапазоне %u-%u.\n",
                            MIN_USER_PORT, MAX_USER_PORT);
                    return 1;
                }
                local_port = (uint16_t)val;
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

    if (mode == 0) {
        fprintf(stderr, "Ошибка: не выбран режим работы (-s или -c).\n");
        print_help(argv[0]);
        return 1;
    }

    if (mode == 's') {
        return server_run(server_port) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (local_port == 0) {
        local_port = generate_default_client_port(server_port);
    }

    /* защита от совпадения порта клиента и сервера */
    if (local_port == server_port) {
        fprintf(stderr, "Ошибка: локальный порт клиента не должен совпадать с портом сервера (%u).\n",
                (unsigned int)server_port);
        return 1;
    }
    return client_run(server_ip, server_port, local_port) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}