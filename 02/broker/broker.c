#include "broker.h"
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

#define SHUTDOWN_TIMEOUT_SEC 3

/* Узел списка подписок: пара (PID подписчика, тема) */
typedef struct SubNode
{
    pid_t pid;
    char topic[MAX_TOPIC_LEN];
    struct SubNode *next;
} SubNode;

/* Узел списка уникальных издателей */
typedef struct PubNode
{
    pid_t pid;
    struct PubNode *next;
} PubNode;

static volatile sig_atomic_t stop_requested = 0;

static void handle_sigint(int sig)
{
    (void)sig;
    stop_requested = 1;
}

static int setup_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы msgrcv сразу прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1)
    {
        perror("broker: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* РАБОТА СО СПИСКАМИ */

static void add_subscription(SubNode **head, pid_t pid, const char *topic)
{
    for (SubNode *curr = *head; curr != NULL; curr = curr->next)
    {
        if (curr->pid == pid && strcmp(curr->topic, topic) == 0)
        {
            return; /* Такая подписка уже существует */
        }
    }

    SubNode *node = (SubNode *)malloc(sizeof(SubNode));
    if (node == NULL)
    {
        perror("broker: malloc SubNode");
        return;
    }

    node->pid = pid;
    strncpy(node->topic, topic, MAX_TOPIC_LEN - 1);
    node->topic[MAX_TOPIC_LEN - 1] = '\0';
    node->next = *head;
    *head = node;

    printf("BROKER: подписчик PID %d подписался на тему '%s'\n", pid, node->topic);
}

static void remove_subscription(SubNode **head, pid_t pid, const char *topic)
{
    SubNode *curr = *head;
    SubNode *prev = NULL;

    while (curr != NULL)
    {
        if (curr->pid == pid && strcmp(curr->topic, topic) == 0)
        {
            if (prev == NULL)
            {
                *head = curr->next;
            }
            else
            {
                prev->next = curr->next;
            }
            printf("BROKER: подписчик PID %d отписался от темы '%s'\n", pid, topic);
            free(curr);
            return;
        }
        prev = curr;
        curr = curr->next;
    }
}

static void add_publisher(PubNode **head, pid_t pid)
{
    for (PubNode *curr = *head; curr != NULL; curr = curr->next)
    {
        if (curr->pid == pid)
        {
            return; /* Издатель уже зарегистрирован */
        }
    }

    PubNode *node = (PubNode *)malloc(sizeof(PubNode));
    if (node == NULL)
    {
        perror("broker: malloc PubNode");
        return;
    }

    node->pid = pid;
    node->next = *head;
    *head = node;

    printf("BROKER: зарегистрирован издатель PID %d\n", pid);
}

static void free_lists(SubNode **subs, PubNode **pubs)
{
    while (*subs != NULL)
    {
        SubNode *tmp = *subs;
        *subs = (*subs)->next;
        free(tmp);
    }
    while (*pubs != NULL)
    {
        PubNode *tmp = *pubs;
        *pubs = (*pubs)->next;
        free(tmp);
    }
}

/* МАРШРУТИЗАЦИЯ И ПАРСИНГ */

static void broadcast_to_subscribers(int msgid, SubNode **subs, const char *topic, const char *payload)
{
    SubNode *curr = *subs;
    SubNode *prev = NULL;

    while (curr != NULL)
    {
        if (strcmp(curr->topic, topic) == 0)
        {
            /* Проверяем, жив ли ещё процесс-подписчик */
            if (kill(curr->pid, 0) == -1 && errno == ESRCH)
            {
                printf("BROKER: подписчик PID %d больше не существует, удаляем подписку\n", curr->pid);
                SubNode *dead = curr;
                if (prev == NULL)
                {
                    *subs = curr->next;
                }
                else
                {
                    prev->next = curr->next;
                }
                curr = curr->next;
                free(dead);
                continue;
            }

            MsgPacket out;
            out.mtype = (long)curr->pid;
            snprintf(out.mtext, sizeof(out.mtext), "[%s] %s", topic, payload);

            if (msgsnd(msgid, &out, strlen(out.mtext) + 1, IPC_NOWAIT) == -1)
            {
                fprintf(stderr, "BROKER: не удалось отправить сообщение PID %d: ", curr->pid);
                perror("");
            }
        }
        prev = curr;
        curr = curr->next;
    }
}

static void process_message(int msgid, SubNode **subs, PubNode **pubs, char *text)
{
    /* Убираем возможный перевод строки в конце */
    size_t len = strlen(text);
    if (len > 0 && text[len - 1] == '\n')
    {
        text[len - 1] = '\0';
    }

    /* Ожидаемый формат: <cmd>,<pid>,<topic>[,<payload>] */
    char *first_comma = strchr(text, ',');
    if (first_comma == NULL)
    {
        fprintf(stderr, "BROKER: некорректный формат сообщения: '%s'\n", text);
        return;
    }
    *first_comma = '\0';    // Разделяем команду и PID
    const char *cmd = text; // Команда: "subscribe", "unsubscribe", "send"

    char *endptr = NULL;
    long raw_pid = strtol(first_comma + 1, &endptr, 10); // PID подписчика/издателя
    if (raw_pid <= 0 || endptr == NULL || *endptr != ',')
    {
        fprintf(stderr, "BROKER: некорректный PID в сообщении\n");
        return;
    }
    pid_t sender_pid = (pid_t)raw_pid;
    char *topic_part = endptr + 1; // Тема и опционально текст сообщения (для "send")

    if (strcmp(cmd, "subscribe") == 0)
    {
        if (*topic_part != '\0')
        {
            add_subscription(subs, sender_pid, topic_part);
        }
    }
    else if (strcmp(cmd, "unsubscribe") == 0)
    {
        if (*topic_part != '\0')
        {
            remove_subscription(subs, sender_pid, topic_part);
        }
    }
    else if (strcmp(cmd, "send") == 0)
    {
        add_publisher(pubs, sender_pid);

        /* Отделяем тему от текста сообщения (если после темы идёт запятая) */
        const char *payload = "";
        char *third_comma = strchr(topic_part, ',');
        if (third_comma != NULL)
        {
            *third_comma = '\0';
            payload = third_comma + 1;
        }

        if (*topic_part != '\0')
        {
            broadcast_to_subscribers(msgid, subs, topic_part, payload);
        }
    }
    else
    {
        fprintf(stderr, "BROKER: неизвестная команда '%s'\n", cmd);
    }
}

/* ЗАВЕРШЕНИЕ РАБОТЫ БРОКЕРА */

static int is_pid_in_subs_before(SubNode *head, SubNode *target)
{ // Проверяет, встречался ли PID подписчика в списке до текущего узла
    for (SubNode *curr = head; curr != target; curr = curr->next)
    {
        if (curr->pid == target->pid)
        {
            return 1;
        }
    }
    return 0;
}

static int is_pid_in_subs(SubNode *head, pid_t pid)
{ // Проверяет, встречался ли PID подписчика в списке
    for (SubNode *curr = head; curr != NULL; curr = curr->next)
    {
        if (curr->pid == pid)
        {
            return 1;
        }
    }
    return 0;
}

static void shutdown_broker(int msgid, SubNode **subs, PubNode **pubs)
{
    printf("\nBROKER: завтершение рабоы, рассылка SIGINT клиентам...\n");

    /* 1. Уведомляем всех уникальных подписчиков */
    for (SubNode *curr = *subs; curr != NULL; curr = curr->next)
    {
        if (!is_pid_in_subs_before(*subs, curr))
        {
            if (kill(curr->pid, SIGINT) == -1 && errno != ESRCH)
            {
                perror("broker: kill subscriber");
            }
        }
    }

    /* 2. Уведомляем всех издателей (если процесс не был одновременно подписчиком) */
    for (PubNode *curr = *pubs; curr != NULL; curr = curr->next)
    {
        if (!is_pid_in_subs(*subs, curr->pid))
        {
            if (kill(curr->pid, SIGINT) == -1 && errno != ESRCH)
            {
                perror("broker: kill publisher");
            }
        }
    }

    /* 3. Ждём освобождения очереди или истечения таймаута */
    time_t start_time = time(NULL);
    struct timespec sleep_ts = {0, 100000000L}; /* 100 мс */

    while (difftime(time(NULL), start_time) < SHUTDOWN_TIMEOUT_SEC)
    { // Ждём, пока очередь не станет пустой
        struct msqid_ds qinfo;
        if (msgctl(msgid, IPC_STAT, &qinfo) == -1)
        {
            break;
        }
        if (qinfo.msg_qnum == 0)
        {
            printf("BROKER: очередь полностью освобождена.\n");
            break;
        }
        nanosleep(&sleep_ts, NULL); // Спим 100 мс, чтобы не нагружать CPU
    }

    /* 4. Удаляем очередь из ядра и очищаем память */
    if (msgctl(msgid, IPC_RMID, NULL) == -1)
    {
        perror("broker: msgctl IPC_RMID");
    }
    else
    {
        printf("BROKER: очередь сообщений удалена.\n");
    }

    free_lists(subs, pubs);
}

/* ТОЧКА ВХОДА БРОКЕРА */

int broker_run(void)
{
    if (setup_signals() == -1)
    { // Настройка обработчика SIGINT
        return -1;
    }

    key_t key = ftok(FTOK_PATH, FTOK_PROJ_ID); // Генерация ключа для очереди сообщений
    if (key == -1)
    {
        perror("broker: ftok");
        return -1;
    }

    /* IPC_CREAT | IPC_EXCL гарантирует, что запустится только один экземпляр брокера */
    int msgid = msgget(key, IPC_CREAT | IPC_EXCL | 0666);
    if (msgid == -1)
    {
        if (errno == EEXIST)
        {
            fprintf(stderr, "Ошибка: брокер сообщений уже запущен (очередь существует).\n");
        }
        else
        {
            perror("broker: msgget");
        }
        return -1;
    }

    printf("BROKER: запущен (PID %d, msqid %d). Нажмите Ctrl+C для остановки.\n", getpid(), msgid);

    SubNode *subs = NULL;
    PubNode *pubs = NULL;
    MsgPacket pkt;

    while (!stop_requested)
    { // Основной цикл обработки сообщений
        ssize_t res = msgrcv(msgid, &pkt, sizeof(pkt.mtext), BROKER_MTYPE, MSG_NOERROR);
        if (res == -1)
        {
            if (errno == EINTR)
            {
                break; /* Прервано сигналом SIGINT */
            }
            perror("broker: msgrcv");
            break;
        }

        /* Гарантируем нуль-терминатор на случай обрезки по MSG_NOERROR */
        pkt.mtext[sizeof(pkt.mtext) - 1] = '\0';
        process_message(msgid, &subs, &pubs, pkt.mtext);
    }

    shutdown_broker(msgid, &subs, &pubs); // Завершение работы брокера: уведомление клиентов, ожидание освобождения очереди, удаление очереди и очистка памяти
    return 0;
}