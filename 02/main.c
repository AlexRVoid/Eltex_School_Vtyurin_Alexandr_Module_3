#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/wait.h>
#include <signal.h>

#include "publisher/publisher.h"
#include "broker/broker.h"
#include "subscriber/subscriber.h"

void print_help(const char *prog_name) {
    printf("Использование: %s [-h] [-v]\n", prog_name);
    printf("  -h    Показать справку\n");
    printf("  -p    Запуск в режиме издателя \n");
    printf("  -s    Запуск в режиме подписчика \n");
    printf("  -b    Запуск в режиме брокера \n");
}



int main(int argc, char *argv[]) {
    int opt;
    char mode = 0; // 0 - не выбран режим, p - издатель, s - подписчик, b - брокер
    pid_t pid;

    while ((opt = getopt(argc, argv, "bpsh")) != -1) {
        switch (opt) {
            case 'p':
                if (mode != 0) {
                    fprintf(stderr, "Ошибка: укажите только один режим работы (-b, -p или -s)\n");
                    return 1;
                }
                mode = (char)opt;
                break;
            case 's':
                if (mode != 0) {
                    fprintf(stderr, "Ошибка: укажите только один режим работы (-b, -p или -s)\n");
                    return 1;
                }
                mode = (char)opt;
                break;
            case 'b':
                if (mode != 0) {
                    fprintf(stderr, "Ошибка: укажите только один режим работы (-b, -p или -s)\n");
                    return 1;
                }
                mode = (char)opt;
                break;
            case 'h': 
                print_help(argv[0]);
                return 0;
            default: // срабатывает при неизвестном ключе или ошибке
                fprintf(stderr, "Не указаны параметры запуска\n");
                return 1;
        }
    }

    /* Оставшиеся позиционные аргументы (если пользователь передал темы при запуске) */
    int topic_count = argc - optind;
    char **topics = &argv[optind];

    switch (mode) {
        case 'b':
            if (topic_count > 0) {
                fprintf(stderr, "Предупреждение: брокер игнорирует список тем в аргументах\n");
            }
            return broker_run() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

        case 'p':
            /* Передаём начальную тему (если есть) или NULL для выбора в меню */
            return publisher_run(topic_count > 0 ? topics[0] : NULL) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

        case 's':
            /* Передаём массив начальных тем (может быть пустым, тогда подписка через меню) */
            return subscriber_run(topics, topic_count) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    return 0;
}
