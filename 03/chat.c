#include "chat.h"
#include "protocol.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <mqueue.h>
#include <poll.h>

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
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("chat: sigaction SIGINT");
        return -1;
    }
    return 0;
}

int chat_run(const ChatQueues *q) {
    if (q == NULL || q->rx_mq == (mqd_t)-1 || q->tx_mq == (mqd_t)-1) {
        return -1;
    }

    if (setup_signals() == -1) {
        return -1;
    }

    printf("Чат запущен (PID %d). Роль: %s.\n",
           (int)getpid(),
           q->is_creator ? "Создатель очередей (приём: _1, отправка: _2)"
                         : "Подключившийся клиент (отправка: _1, приём: _2)");
    printf("Введите сообщение и нажмите Enter (для выхода: /exit, Ctrl+D или Ctrl+C).\n> ");
    fflush(stdout);

    struct pollfd pfds[2]; // 0 - stdin, 1 - очередь сообщений
    pfds[0].fd = STDIN_FILENO;
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = (int)q->rx_mq;
    pfds[1].events = POLLIN;
    pfds[1].revents = 0;

    char recv_buf[MAX_MSG_SIZE]; // Буфер для приёма сообщений из очереди
    char send_buf[MAX_MSG_SIZE]; // Буфер для ввода сообщений пользователем
    int peer_quit = 0;
    int running = 1;

    while (running && !stop_requested) {
        int poll_res = poll(pfds, 2, -1);// Блокируемся до события на stdin или очереди сообщений программа передаёт ядру массив из 2 элементов и таймаут -1 (ждать бесконечно).
        if (poll_res == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("chat: poll");
            break;
        }

        /* 1. Входящие сообщения из очереди */
        if (pfds[1].revents & POLLIN) {
            while (1) {
                unsigned int prio = 0;
                ssize_t bytes = mq_receive(q->rx_mq, recv_buf, MAX_MSG_SIZE, &prio); // Приём сообщения из очереди
                if (bytes >= 0) {
                    size_t end_idx = (size_t)bytes < MAX_MSG_SIZE ? (size_t)bytes : MAX_MSG_SIZE - 1;
                    recv_buf[end_idx] = '\0';

                    if (prio == PRIO_QUIT) {
                        printf("\r\033[K[Система]: собеседник завершил работу.\n");
                        peer_quit = 1;
                        running = 0;
                        break;
                    }

                    printf("\r\033[K[Собеседник]: %s\n> ", recv_buf);
                    fflush(stdout);
                } else {
                    if (errno == EAGAIN) {
                        break;
                    }
                    if (errno == EINTR) {
                        stop_requested = 1;
                        break;
                    }
                    perror("\nchat: mq_receive");
                    peer_quit = 1;
                    running = 0;
                    break;
                }
            }
        }

        /* 2. Ввод пользователя с клавиатуры */
        if (running && !stop_requested && (pfds[0].revents & POLLIN)) {
            if (fgets(send_buf, sizeof(send_buf), stdin) == NULL) { // Обработка EOF или ошибки ввода
                if (!stop_requested && feof(stdin)) {
                    printf("\n[Система]: получен EOF, выход из чата.\n");
                }
                break;
            }

            size_t len = strlen(send_buf);
            if (len > 0 && send_buf[len - 1] == '\n') {
                send_buf[len - 1] = '\0';
            } else {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF) {
                }
            }

            if (strcmp(send_buf, "/exit") == 0) {
                printf("[Система]: выход из чата.\n");
                break;
            }

            if (send_buf[0] != '\0') {
                if (mq_send(q->tx_mq, send_buf, strlen(send_buf) + 1, PRIO_MSG) == -1) {// Отправка сообщения в очередь
                    if (errno == EAGAIN) {
                        fprintf(stderr, "[Система]: очередь переполнена (собеседник не читает сообщения).\n");
                    } else if (errno != EINTR) {
                        perror("chat: mq_send");
                        break;
                    }
                }
            }

            printf("> ");
            fflush(stdout);
        }
    }

    if (stop_requested) {
        printf("\n[Система]: получен сигнал SIGINT, завершение работы...\n");
    }

    if (!peer_quit) {
        if (mq_send(q->tx_mq, QUIT_MARKER, strlen(QUIT_MARKER) + 1, PRIO_QUIT) == -1 && errno != EAGAIN) {
            perror("chat: mq_send quit");
        }
    }

    return 0;
}