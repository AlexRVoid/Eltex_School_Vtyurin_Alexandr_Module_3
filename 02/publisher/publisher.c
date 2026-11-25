#include "publisher.h"
#include "../protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

static volatile sig_atomic_t stop_requested = 0;

static void handle_sigint(int sig) {
    (void)sig;
    stop_requested = 1;
}

static int setup_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Без SA_RESTART: fgets, msgsnd и nanosleep прерываются по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("publisher: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ ВВОДА */

/*
 * Безопасное чтение строки из stdin с удалением '\n' и очисткой хвоста буфера.
 * Возвращает:
 *   0  - строка успешно прочитана
 *  -1  - прервано сигналом (SIGINT) или ошибка ввода
 *  -2  - достигнут конец файла (EOF / Ctrl+D)
*/
static int read_line(char *buf, size_t size) {
    if (fgets(buf, (int)size, stdin) == NULL) { /* fgets вернула NULL — либо EOF, либо ошибка */
        if (stop_requested || errno == EINTR) {
            return -1;
        }
        if (feof(stdin)) {
            return -2;
        }
        return -1;
    }

    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] == '\n') {
        buf[len - 1] = '\0';
    } else {
        /* Пользователь ввёл строку длиннее буфера — дочитываем остаток до '\n' */
        int ch;
        while ((ch = getchar()) != '\n' && ch != EOF) {
            /* отбрасываем лишние символы */
        }
    }
    return 0;
}

static int set_topic(char *dest_topic, const char *new_topic) { // Устанавливает тему для публикации из параметров запуска
    if (new_topic == NULL || new_topic[0] == '\0') {
        fprintf(stderr, "Ошибка: имя темы не может быть пустым.\n");
        return -1;
    }
    if (strlen(new_topic) >= MAX_TOPIC_LEN) {
        fprintf(stderr, "Ошибка: длина темы превышает %d символов.\n", MAX_TOPIC_LEN - 1);
        return -1;
    }
    if (strchr(new_topic, ',') != NULL) {
        fprintf(stderr, "Ошибка: имя темы не должно содержать запятую ','.\n");
        return -1;
    }

    strncpy(dest_topic, new_topic, MAX_TOPIC_LEN - 1);
    dest_topic[MAX_TOPIC_LEN - 1] = '\0';
    return 0;
}

static int prompt_topic(char *current_topic) { // Запрашивает у пользователя тему для публикации, если она не была передана в параметрах запуска
    char input[MAX_TOPIC_LEN];

    while (!stop_requested) {
        printf("Введите название темы (без запятых): ");
        fflush(stdout);// отчистка буфера stdout, чтобы сообщение сразу появилось в консоли

        int res = read_line(input, sizeof(input));
        if (res != 0) {
            return -1;
        }
        if (set_topic(current_topic, input) == 0) {
            return 0;
        }
    }
    return -1;
}

/* ОТПРАВКА СООБЩЕНИЙ В ОЧЕРЕДЬ */

/*
 * Формирует и отправляет сообщение брокеру.
 * Возвращает 0 при успехе, -1 при ошибке или закрытии очереди/сигнале.
*/
static int publish_message(int msgid, pid_t my_pid, const char *topic, const char *payload) {
    MsgPacket pkt; // структура сообщения для очереди
    pkt.mtype = BROKER_MTYPE; /* Приоритет 1 — для брокера */

    int written = snprintf(pkt.mtext, sizeof(pkt.mtext), "send,%d,%s,%s",
                           (int)my_pid, topic, payload); // Формируем текст сообщения в формате: "send,<pid>,<topic>,<payload>"
    if (written < 0 || (size_t)written >= sizeof(pkt.mtext)) {
        fprintf(stderr, "PUBLISHER: итоговое сообщение слишком длинное.\n");
        return 0; /* Не фатальная ошибка очереди, продолжаем работу */
    }

    if (msgsnd(msgid, &pkt, strlen(pkt.mtext) + 1, 0) == -1) {// Отправляем сообщение в очередь
        if (errno == EINTR) {
            return -1; /* Получен SIGINT */
        }
        if (errno == EIDRM || errno == EINVAL) {
            fprintf(stderr, "\nPUBLISHER: очередь сообщений удалена брокером.\n");
        } else {
            perror("publisher: msgsnd");
        }
        return -1;
    }

    return 0;
}

static int auto_generate_messages(int msgid, pid_t my_pid, const char *topic) {// Автогенерация сообщений с задержкой между ними для теста работы брокера и подписчиков
    char count_buf[32];
    printf("Сколько тестовых сообщений отправить? (1-100): ");
    fflush(stdout);

    if (read_line(count_buf, sizeof(count_buf)) != 0) {
        return -1;
    }

    char *endptr = NULL;
    long count = strtol(count_buf, &endptr, 10);
    if (count <= 0 || count > 100 || endptr == count_buf || *endptr != '\0') {
        fprintf(stderr, "Некорректное число. Укажите значение от 1 до 100.\n");
        return 0;
    }

    struct timespec delay = {0, 500000000L}; /* 500 мс между сообщениями */
    char payload[MAX_PAYLOAD_LEN];

    for (long i = 1; i <= count && !stop_requested; i++) {
        snprintf(payload, sizeof(payload), "Авто-сообщение #%ld от издателя PID %d", i, (int)my_pid);
        if (publish_message(msgid, my_pid, topic, payload) == -1) {
            return -1;
        }
        printf("  -> Отправлено [%s]: %s\n", topic, payload);

        if (i < count) {
            if (nanosleep(&delay, NULL) == -1 && errno == EINTR) {
                return -1;
            }
        }
    }

    return 0;
}

/* ТОЧКА ВХОДА ИЗДАТЕЛЯ */

int publisher_run(const char *initial_topic) {
    if (setup_signals() == -1) {// Установка обработчика SIGINT
        return -1;
    }

    key_t key = ftok(FTOK_PATH, FTOK_PROJ_ID); // Генерация ключа для очереди сообщений
    if (key == -1) {
        perror("publisher: ftok");
        return -1;
    }

    /* Подключаемся к существующей очереди БЕЗ флага IPC_CREAT */
    int msgid = msgget(key, 0666);
    if (msgid == -1) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: очередь сообщений не найдена. Сначала запустите брокер (-b).\n");
        } else {
            perror("publisher: msgget");
        }
        return -1;
    }

    pid_t my_pid = getpid();// Получаем PID текущего процесса издателя
    char current_topic[MAX_TOPIC_LEN] = {0};

    printf("PUBLISHER: запущен (PID %d, msqid %d).\n", (int)my_pid, msgid);

    /* Если тема передана в argv — валидируем её, иначе запрашиваем в консоли */
    if (initial_topic != NULL) {
        if (set_topic(current_topic, initial_topic) == -1) {
            return -1;
        }
    } else {
        if (prompt_topic(current_topic) == -1) {
            return 0;
        }
    }

    char choice[16];
    char payload[MAX_PAYLOAD_LEN];

    while (!stop_requested) {// Основной цикл работы издателя: вывод меню, обработка выбора пользователя, отправка сообщений в очередь
        printf("\n=== ИЗДАТЕЛЬ (PID %d) | Текущая тема: [%s] ===\n", (int)my_pid, current_topic);
        printf("  1. Сменить тему\n");
        printf("  2. Ввести и отправить сообщение\n");
        printf("  3. Запустить автогенерацию сообщений\n");
        printf("  0. Выход\n");
        printf("Выбор: ");
        fflush(stdout);

        int read_res = read_line(choice, sizeof(choice));
        if (read_res == -1) {
            break; /* Прервано по SIGINT */
        }
        if (read_res == -2) {
            printf("\nПолучен EOF, завершение работы издателя.\n");
            break;
        }

        if (strcmp(choice, "1") == 0) {
            if (prompt_topic(current_topic) == -1) {
                break;
            }
        } else if (strcmp(choice, "2") == 0) {
            printf("Введите текст сообщения: ");
            fflush(stdout);
            if (read_line(payload, sizeof(payload)) != 0) {
                break;
            }
            if (publish_message(msgid, my_pid, current_topic, payload) == -1) {
                break;
            }
            printf("Сообщение отправлено в тему [%s].\n", current_topic);
        } else if (strcmp(choice, "3") == 0) {
            if (auto_generate_messages(msgid, my_pid, current_topic) == -1) {
                break;
            }
        } else if (strcmp(choice, "0") == 0) {
            printf("Завершение работы издателя.\n");
            break;
        } else {
            fprintf(stderr, "Неизвестный пункт меню '%s'.\n", choice);
        }
    }

    if (stop_requested) {
        printf("\nPUBLISHER: получен сигнал завершения (SIGINT).\n");
    }

    return 0;
}