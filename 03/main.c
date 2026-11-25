#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "init_queue.h"
#include "chat.h"
#include "protocol.h"

static void print_help(const char *prog_name) {
    printf("Использование: %s [-h] <имя_очереди>\n", prog_name);
    printf("  <имя_очереди>  Базовое имя для очередей (<имя>_1 и <имя>_2)\n");
    printf("  -h             Показать справку\n");
}

int main(int argc, char *argv[]) {
    int opt;

    while ((opt = getopt(argc, argv, "h")) != -1) {
        switch (opt) {
            case 'h':
                print_help(argv[0]);
                return 0;
            default:
                print_help(argv[0]);
                return 1;
        }
    }

    if (optind >= argc) {
        fprintf(stderr, "Ошибка: не указано имя очереди сообщений.\n");
        print_help(argv[0]);
        return 1;
    }

    ChatQueues queues;
    if (mq_init(&queues, argv[optind]) == -1) {
        return EXIT_FAILURE;
    }

    int status = chat_run(&queues);

    mq_cleanup(&queues);

    return status == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}