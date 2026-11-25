#include "init_queue.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

static int build_queue_names(const char *base_name, char *q1_name, char *q2_name, size_t size) {
    if (base_name == NULL) {
        return -1;
    }

    const char *clean = base_name;
    while (*clean == '/') {
        clean++;
    }

    if (*clean == '\0' || strchr(clean, '/') != NULL) {
        fprintf(stderr, "Ошибка: имя очереди не должно быть пустым или содержать внутренние '/'.\n");
        return -1;
    }

    int len1 = snprintf(q1_name, size, "/%s_1", clean);
    int len2 = snprintf(q2_name, size, "/%s_2", clean);

    if (len1 < 0 || (size_t)len1 >= size || len2 < 0 || (size_t)len2 >= size) {
        fprintf(stderr, "Ошибка: слишком длинное имя очереди.\n");
        return -1;
    }

    return 0;
}

int mq_init(ChatQueues *q, const char *base_name) {
    if (q == NULL) {
        return -1;
    }

    memset(q, 0, sizeof(*q));
    q->rx_mq = (mqd_t)-1; // Инициализация дескрипторов очередей как недействительных
    q->tx_mq = (mqd_t)-1;

    if (build_queue_names(base_name, q->q1_name, q->q2_name, MAX_QUEUE_NAME) == -1) {
        return -1;
    }

    struct mq_attr attr;
    memset(&attr, 0, sizeof(attr));
    attr.mq_maxmsg  = MAX_MSGS; // Настройка максимального количества сообщений в очереди
    attr.mq_msgsize = MAX_MSG_SIZE; // Настройка максимального размера сообщения в очереди

    /* Пробуем атомарно создать первую очередь */
    mqd_t fd1 = mq_open(q->q1_name, O_RDONLY | O_CREAT | O_EXCL | O_NONBLOCK, 0666, &attr);

    if (fd1 != (mqd_t)-1) { // Успешно создали первую очередь, значит, это первый процесс
        /* Первый процесс: создаём обе очереди (_1 на чтение, _2 на запись) */
        q->is_creator = 1;
        q->rx_mq = fd1;
        q->tx_mq = mq_open(q->q2_name, O_WRONLY | O_CREAT | O_NONBLOCK, 0666, &attr);

        if (q->tx_mq == (mqd_t)-1) {
            perror("mq_init: mq_open q2 (create)");
            mq_close(q->rx_mq);
            mq_unlink(q->q1_name);
            q->rx_mq = (mqd_t)-1;
            return -1;
        }
    } else if (errno == EEXIST) { // Вторая очередь уже существует, значит, это второй процесс
        /* Второй процесс: подключаемся зеркально (_1 на запись, _2 на чтение) */
        q->is_creator = 0;
        q->tx_mq = mq_open(q->q1_name, O_WRONLY | O_NONBLOCK);
        q->rx_mq = mq_open(q->q2_name, O_RDONLY | O_NONBLOCK);

        if (q->tx_mq == (mqd_t)-1 || q->rx_mq == (mqd_t)-1) {
            perror("mq_init: mq_open (connect)");
            mq_cleanup(q);
            return -1;
        }
    } else {
        perror("mq_init: mq_open q1");
        return -1;
    }

    return 0;
}

void mq_cleanup(ChatQueues *q) {
    if (q == NULL) {
        return;
    }

    if (q->rx_mq != (mqd_t)-1) {
        mq_close(q->rx_mq);
        q->rx_mq = (mqd_t)-1;
    }

    if (q->tx_mq != (mqd_t)-1) {
        mq_close(q->tx_mq);
        q->tx_mq = (mqd_t)-1;
    }

    if (q->is_creator) {
        if (mq_unlink(q->q1_name) == -1 && errno != ENOENT) {
            perror("mq_cleanup: mq_unlink q1");
        }
        if (mq_unlink(q->q2_name) == -1 && errno != ENOENT) {
            perror("mq_cleanup: mq_unlink q2");
        }
        printf("[Система]: очереди '%s' и '%s' удалены.\n", q->q1_name, q->q2_name);
        q->is_creator = 0;
    }
}