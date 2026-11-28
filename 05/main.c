#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "protocol.h"
#include "producer.h"
#include "consumer.h"

static void print_help(const char *prog_name) {
    printf("Использование: %s (-p [-s размер] | -c) [-h]\n", prog_name);
    printf("  -p           Запустить в режиме производителя\n");
    printf("  -s <размер>  Размер разделяемой памяти в байтах (по умолчанию %u)\n", DEFAULT_SHM_SIZE);
    printf("  -c           Запустить в режиме потребителя\n");
    printf("  -h           Показать справку\n");
}

int main(int argc, char *argv[]) {
    int opt;
    char mode = 0;
    size_t shm_size = DEFAULT_SHM_SIZE;

    while ((opt = getopt(argc, argv, "pcs:h")) != -1) {
        switch (opt) {
            case 'p':
            case 'c':
                if (mode != 0) {
                    fprintf(stderr, "Ошибка: укажите только один режим (-p или -c).\n");
                    return 1;
                }
                mode = (char)opt;
                break;

            case 's': {
                char *endptr = NULL;
                unsigned long val = strtoul(optarg, &endptr, 10);
                if (val == 0 || endptr == optarg || *endptr != '\0') {
                    fprintf(stderr, "Ошибка: некорректный размер памяти '%s'.\n", optarg);
                    return 1;
                }
                shm_size = (size_t)val;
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
        fprintf(stderr, "Ошибка: не выбран режим работы.\n");
        print_help(argv[0]);
        return 1;
    }

    if (mode == 'p') {
        return producer_run(shm_size) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    return consumer_run() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}