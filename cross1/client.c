#define _DEFAULT_SOURCE

#include "client.h"
#include "protocol.h"
#include "raw_udp.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <poll.h>
#include <arpa/inet.h>

static volatile sig_atomic_t stop_requested = 0;

static void handle_exit_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

static int setup_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_exit_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Без SA_RESTART: poll() сразу прерывается по SIGINT/SIGTERM */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("client: sigaction SIGINT");
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("client: sigaction SIGTERM");
        return -1;
    }
    return 0;
}

int client_run(const char *server_ip, uint16_t server_port, uint16_t local_port) {
    if (server_ip == NULL) {
        return -1;
    }

    if (setup_signals() == -1) {
        return -1;
    }

    struct in_addr srv_in; // бинарный IPv4-адрес сервера
    int pton_res = inet_pton(AF_INET, server_ip, &srv_in);
    if (pton_res <= 0) {
        if (pton_res == 0) {
            fprintf(stderr, "Ошибка: некорректный IPv4-адрес сервера '%s'.\n", server_ip);
        } else {
            perror("client: inet_pton");
        }
        return -1;
    }

    int raw_fd = raw_udp_open(); // дескриптор сырого UDP-сокета клиента
    if (raw_fd == -1) {
        return -1;
    }

    printf("RAW ECHO-CLIENT запущен (локальный порт: %u -> сервер %s:%u).\n",
           (unsigned int)local_port, server_ip, (unsigned int)server_port);
    printf("Введите сообщение и нажмите Enter (выход: /exit, Ctrl+D или Ctrl+C).\n> ");
    fflush(stdout);

    struct pollfd pfds[2]; // массив дескрипторов для мультиплексирования
    pfds[0].fd = STDIN_FILENO;
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = raw_fd;
    pfds[1].events = POLLIN;
    pfds[1].revents = 0;

    char input_buf[MAX_TEXT_LEN];
    RawUdpDatagram dgram; // структура принятого от сервера эхо-ответа

    while (!stop_requested) {
        int poll_res = poll(pfds, 2, -1);
        if (poll_res == -1) {
            if (errno == EINTR) {
                break; /* Прервано сигналом SIGINT или SIGTERM */
            }
            perror("client: poll");
            break;
        }

        /* 1. Входящие UDP-пакеты на raw-сокете (вычитываем всю очередь до EAGAIN) */
        if (pfds[1].revents & POLLIN) {
            while (!stop_requested) {
                int rx_res = raw_udp_recv(raw_fd, local_port, &dgram);
                if (rx_res == -2) {
                    break; /* Очередь пуста, возвращаемся в poll() */
                }
                if (rx_res < 0) {
                    if (errno == EINTR) {
                        stop_requested = 1;
                        break;
                    }
                    perror("\nclient: raw_udp_recv");
                    stop_requested = 1;
                    break;
                }
                if (rx_res == 0) {
                    continue; /* Фоновый UDP-пакет — читаем следующий */
                }

                if (dgram.src_ip_net == srv_in.s_addr &&
                    dgram.src_port == server_port &&
                    dgram.pkt_type == PKT_DATA) {
                    printf("\r\033[K[Ответ сервера]: %s\n> ", dgram.payload);
                    fflush(stdout);
                }
            }
        }
        
        /* 2. Ввод пользователя с клавиатуры */
        if (!stop_requested && (pfds[0].revents & POLLIN)) {
            if (fgets(input_buf, sizeof(input_buf), stdin) == NULL) {
                if (!stop_requested && feof(stdin)) {
                    printf("\n[Клиент]: получен EOF, штатное завершение.\n");
                }
                break;
            }

            size_t len = strlen(input_buf);
            if (len > 0 && input_buf[len - 1] == '\n') {
                input_buf[len - 1] = '\0';
            } else {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF) {
                }
            }

            if (strcmp(input_buf, "/exit") == 0) {
                printf("[Клиент]: штатный выход.\n");
                break;
            }

            if (input_buf[0] != '\0') {
                if (raw_udp_send(raw_fd, local_port, srv_in.s_addr, server_port,
                                 PKT_DATA, input_buf, strlen(input_buf) + 1U) == -1) {
                    if (errno != EINTR) {
                        perror("client: raw_udp_send");
                    }
                    break;
                }
            }

            printf("> ");
            fflush(stdout);
        }
    }

    if (stop_requested) {
        printf("\n[Клиент]: получен сигнал завершения.\n");
    }

    /* При любом штатном выходе (включая SIGINT/SIGTERM) отправляем PKT_CLOSE для сброса счётчика */
    if (raw_udp_send(raw_fd, local_port, srv_in.s_addr, server_port,
                     PKT_CLOSE, NULL, 0) == -1) {
        perror("client: отправка PKT_CLOSE");
    } else {
        printf("[Клиент]: уведомление о закрытии отправлено серверу.\n");
    }

    close(raw_fd);
    return 0;
}