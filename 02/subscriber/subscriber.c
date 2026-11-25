
#include "subscriber.h"
#include "../protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

/* Узел локального списка активных подписок текущего процесса */
typedef struct TopicNode {
    char topic[MAX_TOPIC_LEN];
    struct TopicNode *next;
} TopicNode;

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
    sa.sa_flags = 0; /* Без SA_RESTART: poll() и fgets() сразу прерываются по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("subscriber: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* РАБОТА С ЛОКАЛЬНЫМ СПИСКОМ ТЕМ */

static int has_topic(const TopicNode *head, const char *topic) { // Проверяет, есть ли тема в локальном списке активных подписок
    for (const TopicNode *curr = head; curr != NULL; curr = curr->next) {
        if (strcmp(curr->topic, topic) == 0) {
            return 1;
        }
    }
    return 0;
}

static int add_local_topic(TopicNode **head, const char *topic) { // Добавляет тему в локальный список активных подписок
    if (has_topic(*head, topic)) {
        return 0; /* Уже подписаны */
    }

    TopicNode *node = (TopicNode *)malloc(sizeof(TopicNode));
    if (node == NULL) {
        perror("subscriber: malloc TopicNode");
        return -1;
    }

    strncpy(node->topic, topic, MAX_TOPIC_LEN - 1);
    node->topic[MAX_TOPIC_LEN - 1] = '\0';
    node->next = *head;
    *head = node;
    return 1;
}

static int remove_local_topic(TopicNode **head, const char *topic) { // Удаляет тему из локального списка активных подписок
    TopicNode *curr = *head;
    TopicNode *prev = NULL;

    while (curr != NULL) {
        if (strcmp(curr->topic, topic) == 0) {
            if (prev == NULL) {
                *head = curr->next;
            } else {
                prev->next = curr->next;
            }
            free(curr);
            return 1;
        }
        prev = curr;
        curr = curr->next;
    }
    return 0;
}

static void free_topics(TopicNode **head) {// Освобождает память локального списка активных подписок
    while (*head != NULL) {
        TopicNode *tmp = *head;
        *head = (*head)->next;
        free(tmp);
    }
}

static void print_active_topics(const TopicNode *head) {// Выводит список активных подписок текущего процесса
    printf("Активные подписки: ");
    if (head == NULL) {
        printf("(нет активных тем)\n");
        return;
    }
    for (const TopicNode *curr = head; curr != NULL; curr = curr->next) {
        printf("[%s]%s", curr->topic, curr->next != NULL ? ", " : "\n");
    }
}

/* ВВОД И ОТПРАВКА УПРАВЛЯЮЩИХ КОМАНД */

static int validate_topic(const char *topic) {// Проверяет корректность имени темы: не пустое, не слишком длинное, без запятых
    if (topic == NULL || topic[0] == '\0') {
        fprintf(stderr, "Ошибка: имя темы не может быть пустым.\n");
        return -1;
    }
    if (strlen(topic) >= MAX_TOPIC_LEN) {
        fprintf(stderr, "Ошибка: длина темы превышает %d символов.\n", MAX_TOPIC_LEN - 1);
        return -1;
    }
    if (strchr(topic, ',') != NULL) {
        fprintf(stderr, "Ошибка: имя темы не должно содержать запятую ','.\n");
        return -1;
    }
    return 0;
}

static int read_line(char *buf, size_t size) { // Читает строку из stdin, обрезает '\n', очищает остаток длинной строки
    if (fgets(buf, (int)size, stdin) == NULL) {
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
        int ch;
        while ((ch = getchar()) != '\n' && ch != EOF) {
            /* очищаем остаток длинной строки */
        }
    }
    return 0;
}

/*
 * Отправляет брокеру служебное сообщение (mtype = 1):
 * "subscribe,<pid>,<topic>" или "unsubscribe,<pid>,<topic>"
 */
static int send_control_msg(int msgid, pid_t my_pid, const char *action, const char *topic, int flags) {
    MsgPacket pkt;
    pkt.mtype = BROKER_MTYPE; /* Приоритет 1 — для брокера */

    int written = snprintf(pkt.mtext, sizeof(pkt.mtext), "%s,%d,%s",
                           action, (int)my_pid, topic);
    if (written < 0 || (size_t)written >= sizeof(pkt.mtext)) {
        return -1;
    }

    if (msgsnd(msgid, &pkt, strlen(pkt.mtext) + 1, flags) == -1) {
        return -1;
    }
    return 0;
}

static int subscribe_topic(int msgid, pid_t my_pid, TopicNode **topics, const char *topic) { // Подписывает текущий процесс на указанную тему, отправляя брокеру сообщение "subscribe"
    if (validate_topic(topic) == -1) {
        return 0; /* Некорректный ввод пользователя — не роняем процесс */
    }
    if (has_topic(*topics, topic)) {
        printf("Вы уже подписаны на тему [%s].\n", topic);
        return 0;
    }

    if (send_control_msg(msgid, my_pid, "subscribe", topic, 0) == -1) {
        if (errno == EIDRM || errno == EINVAL) {
            fprintf(stderr, "SUBSCRIBER: очередь сообщений удалена брокером.\n");
        } else if (errno != EINTR) {
            perror("subscriber: msgsnd subscribe");
        }
        return -1;
    }

    if (add_local_topic(topics, topic) == -1) {
        return -1;
    }

    printf("Подписка на тему [%s] оформлена.\n", topic);
    return 0;
}

static int unsubscribe_topic(int msgid, pid_t my_pid, TopicNode **topics, const char *topic) {// Отписывает текущий процесс от указанной темы, отправляя брокеру сообщение "unsubscribe"
    if (!remove_local_topic(topics, topic)) {
        printf("Вы не подписаны на тему [%s].\n", topic);
        return 0;
    }

    if (send_control_msg(msgid, my_pid, "unsubscribe", topic, IPC_NOWAIT) == -1) {
        if (errno == EIDRM || errno == EINVAL) {
            return -1;
        }
    }

    printf("Отписка от темы [%s] выполнена.\n", topic);
    return 0;
}

static void print_menu(void) {
    printf("\n--- МЕНЮ ПОДПИСЧИКА ---\n");
    printf("  1. Подписаться на тему\n");
    printf("  2. Отписаться от темы\n");
    printf("  3. Показать мои подписки\n");
    printf("  0. Выход\n");
    printf("Выбор: ");
    fflush(stdout);
}

/* ==================== ТОЧКА ВХОДА ПОДПИСЧИКА ==================== */

int subscriber_run(char **initial_topics, int initial_count) {
    if (setup_signals() == -1) { // Настройка обработчика SIGINT
        return -1;
    }

    key_t key = ftok(FTOK_PATH, FTOK_PROJ_ID); // Генерация ключа для очереди сообщений
    if (key == -1) {
        perror("subscriber: ftok");
        return -1;
    }

    int msgid = msgget(key, 0666);// Подключаемся к существующей очереди БЕЗ флага IPC_CREAT
    if (msgid == -1) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: очередь сообщений не найдена. Сначала запустите брокер (-b).\n");
        } else {
            perror("subscriber: msgget");
        }
        return -1;
    }

    pid_t my_pid = getpid();
    TopicNode *topics = NULL;
    int queue_alive = 1;

    printf("SUBSCRIBER: запущен (PID %d, msqid %d).\n", (int)my_pid, msgid);

    /* 1. Подписываемся на начальные темы, если они переданы в аргументах запуска */
    for (int i = 0; i < initial_count; i++) {
        if (subscribe_topic(msgid, my_pid, &topics, initial_topics[i]) == -1) {
            free_topics(&topics);
            return -1;
        }
    }

    print_menu();

    struct pollfd pfd; // Настройка poll() для ожидания ввода с клавиатуры
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;

    MsgPacket pkt;
    char choice[16];
    char topic_buf[MAX_TOPIC_LEN];

    /* 2. Основной цикл: мультиплексирование приёма из очереди и консольного ввода */
    while (!stop_requested) {
        /* 2.1. Вычитываем все накопившиеся сообщения с mtype == my_pid без блокировки */
        ssize_t res = msgrcv(msgid, &pkt, sizeof(pkt.mtext), (long)my_pid, IPC_NOWAIT | MSG_NOERROR);
        if (res >= 0) {
            pkt.mtext[sizeof(pkt.mtext) - 1] = '\0';
            printf("\n>>> ПОЛУЧЕНО: %s\n", pkt.mtext);
            printf("Выбор: ");
            fflush(stdout);
            continue; /* Проверяем, не пришло ли сразу ещё несколько сообщений */
        }

        if (errno != ENOMSG) {
            if (errno == EINTR) {
                break; /* Прервано по SIGINT */
            }
            if (errno == EIDRM || errno == EINVAL) {
                printf("\nSUBSCRIBER: очередь сообщений удалена брокером.\n");
                queue_alive = 0;
            } else {
                perror("\nsubscriber: msgrcv");
            }
            break;
        }

        /* 2.2. Ожидаем ввод с клавиатуры не более 100 мс */
        int poll_res = poll(&pfd, 1, 100);
        if (poll_res == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("subscriber: poll");
            break;
        }

        if (poll_res > 0 && (pfd.revents & POLLIN)) {
            int read_res = read_line(choice, sizeof(choice));
            if (read_res == -1) {
                break;
            }
            if (read_res == -2) {
                printf("\nПолучен EOF, завершение работы подписчика.\n");
                break;
            }

            if (strcmp(choice, "1") == 0) {
                printf("Введите тему для подписки: ");
                fflush(stdout);
                if (read_line(topic_buf, sizeof(topic_buf)) != 0) {
                    break;
                }
                if (subscribe_topic(msgid, my_pid, &topics, topic_buf) == -1) {
                    queue_alive = 0;
                    break;
                }
            } else if (strcmp(choice, "2") == 0) {
                print_active_topics(topics);
                printf("Введите тему для отписки: ");
                fflush(stdout);
                if (read_line(topic_buf, sizeof(topic_buf)) != 0) {
                    break;
                }
                if (unsubscribe_topic(msgid, my_pid, &topics, topic_buf) == -1) {
                    queue_alive = 0;
                    break;
                }
            } else if (strcmp(choice, "3") == 0) {
                print_active_topics(topics);
            } else if (strcmp(choice, "0") == 0) {
                printf("Завершение работы подписчика.\n");
                break;
            } else {
                fprintf(stderr, "Неизвестный пункт меню '%s'.\n", choice);
            }

            print_menu();
        }
    }

    if (stop_requested) {
        printf("\nSUBSCRIBER: получен сигнал завершения (SIGINT).\n");
    }

    /* 3. При штатном или сигнальном выходе уведомляем брокер об отписке от всех тем */
    if (queue_alive) {
        for (TopicNode *curr = topics; curr != NULL; curr = curr->next) {
            if (send_control_msg(msgid, my_pid, "unsubscribe", curr->topic, IPC_NOWAIT) == -1) {
                break; /* Очередь уже удалена или переполнена — прекращаем отправку */
            }
        }
    }

    free_topics(&topics);
    return 0;
}