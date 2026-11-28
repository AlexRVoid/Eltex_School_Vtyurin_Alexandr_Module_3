#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "protocol.h"
#include "raw_sniffer.h"
#include "report.h"

static void print_help(const char *prog_name) {
    printf("Использование: sudo %s [параметры]\n", prog_name);
    printf("Параметры:\n");
    printf("  -f <1|2|3>   Выбор фильтра заранее (1 = чат Задания 6, 2 = DNS UDP/53, 3 = все UDP)\n");
    printf("  -i <iface>   Сетевой интерфейс (например, lo, eth0, enp0s3; по умолчанию все)\n");
    printf("  -p <port>    Порт чата из Задания 6 (по умолчанию %u)\n", DEFAULT_CHAT_PORT);
    printf("  -u <port>    Фильтр по произвольному UDP-порту (для режима 3)\n");
    printf("  -c <count>   Остановить захват после N пакетов (по умолчанию до Ctrl+C)\n");
    printf("  -o <file>    Файл для сохранения отчёта (по умолчанию %s)\n", DEFAULT_REPORT_FILE);
    printf("  -h           Показать справку\n");
}

static FilterMode prompt_filter_choice(uint16_t chat_port, uint16_t *custom_port) {
    char buf[32];

    while (1) {
        printf("=== ВЫБОР ФИЛЬТРА ЗАХВАТА UDP-СЕГМЕНТОВ ===\n");
        printf("  1. Сообщения группового UDP-чата из Задания 6 (порт %u)\n",
               (unsigned int)chat_port);
        printf("  2. Трафик протокола DNS поверх UDP (порт 53)\n");
        printf("  3. Все UDP-сегменты (или фильтр по произвольному порту)\n");
        printf("Ваш выбор (1-3): ");
        fflush(stdout);

        if (fgets(buf, sizeof(buf), stdin) == NULL) {
            return FILTER_CHAT_TASK6;
        }

        if (buf[0] == '1' && (buf[1] == '\n' || buf[1] == '\0')) {
            return FILTER_CHAT_TASK6;
        }
        if (buf[0] == '2' && (buf[1] == '\n' || buf[1] == '\0')) {
            return FILTER_DNS;
        }
        if (buf[0] == '3' && (buf[1] == '\n' || buf[1] == '\0')) {
            printf("Введите номер UDP-порта для фильтрации (или Enter для захвата всех UDP): ");
            fflush(stdout);
            if (fgets(buf, sizeof(buf), stdin) != NULL && buf[0] != '\n' && buf[0] != '\0') {
                char *endptr = NULL;
                unsigned long p = strtoul(buf, &endptr, 10);
                if (p > 0 && p <= 65535 && (*endptr == '\n' || *endptr == '\0')) {
                    *custom_port = (uint16_t)p;
                }
            }
            return FILTER_ALL_UDP;
        }

        fprintf(stderr, "Некорректный ввод. Введите 1, 2 или 3.\n\n");
    }
}

int main(int argc, char *argv[]) {
    int opt;
    int filter_selected = 0;
    SnifferConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.chat_port = DEFAULT_CHAT_PORT;

    const char *report_file = DEFAULT_REPORT_FILE;

    while ((opt = getopt(argc, argv, "f:i:p:u:c:o:h")) != -1) {
        switch (opt) {
            case 'f': {
                int m = atoi(optarg);
                if (m < 1 || m > 3) {
                    fprintf(stderr, "Ошибка: номер фильтра должен быть 1, 2 или 3.\n");
                    return 1;
                }
                cfg.mode = (FilterMode)m;
                filter_selected = 1;
                break;
            }

            case 'i':
                cfg.iface_name = optarg;
                break;

            case 'p': {
                char *endptr = NULL;
                unsigned long p = strtoul(optarg, &endptr, 10);
                if (endptr == optarg || *endptr != '\0' || p == 0 || p > 65535) {
                    fprintf(stderr, "Ошибка: некорректный порт '%s'.\n", optarg);
                    return 1;
                }
                cfg.chat_port = (uint16_t)p;
                break;
            }

            case 'u': {
                char *endptr = NULL;
                unsigned long p = strtoul(optarg, &endptr, 10);
                if (endptr == optarg || *endptr != '\0' || p == 0 || p > 65535) {
                    fprintf(stderr, "Ошибка: некорректный пользовательский порт '%s'.\n", optarg);
                    return 1;
                }
                cfg.custom_port = (uint16_t)p;
                break;
            }

            case 'c': {
                char *endptr = NULL;
                unsigned long cnt = strtoul(optarg, &endptr, 10);
                if (endptr == optarg || *endptr != '\0' || cnt == 0) {
                    fprintf(stderr, "Ошибка: некорректное количество пакетов '%s'.\n", optarg);
                    return 1;
                }
                cfg.max_packets = (size_t)cnt;
                break;
            }

            case 'o':
                report_file = optarg;
                break;

            case 'h':
                print_help(argv[0]);
                return 0;

            default:
                print_help(argv[0]);
                return 1;
        }
    }

    if (!filter_selected) {
        cfg.mode = prompt_filter_choice(cfg.chat_port, &cfg.custom_port);
    }

    CaptureList captured;
    capture_list_init(&captured);

    if (sniffer_run(&cfg, &captured) == -1) {
        capture_list_free(&captured);
        return EXIT_FAILURE;
    }

    report_print_stdout(&captured, cfg.mode);
    report_save_to_file(&captured, cfg.mode, report_file);

    capture_list_free(&captured);
    return EXIT_SUCCESS;
}