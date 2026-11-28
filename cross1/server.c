#define _DEFAULT_SOURCE

#include "server.h"
#include "protocol.h"
#include "raw_udp.h"
#include "client_table.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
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
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы recvfrom() прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("server: sigaction SIGINT");
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("server: sigaction SIGTERM");
        return -1;
    }
    return 0;
}

int server_run(uint16_t server_port) {
    if (setup_signals() == -1) {
        return -1;
    }

    int raw_fd = raw_udp_open(); // открытие сетевого сокета
    if (raw_fd == -1) {
        return -1;
    }

    ClientTable clients; // хеш-таблица активных клиентов.
    client_table_init(&clients); // инициализация таблицы

    printf("RAW ECHO-SERVER запущен на UDP-порту %u (остановка: Ctrl+C)...\n",
           (unsigned int)server_port);

    RawUdpDatagram dgram; // структура для очередного принятого пакета.
    char ip_str[INET_ADDRSTRLEN]; // строковое представление IPv4 клиента для логов.
    char reply_buf[MAX_REPLY_LEN]; // буфер формирования ответа вида "<текст> <номер>"

    struct pollfd pfd;
    pfd.fd = raw_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    while (!stop_requested) {
        int poll_res = poll(&pfd, 1, -1);
        if (poll_res == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("server: poll");
            break;
        }

        if (!(pfd.revents & POLLIN)) {
            continue;
        }

        while (!stop_requested) {
            int res = raw_udp_recv(raw_fd, server_port, &dgram);
            if (res == -2) {
                break; /* Очередь приёма пуста */
            }
            if (res < 0) {
                if (errno == EINTR) {
                    stop_requested = 1;
                    break;
                }
                perror("server: raw_udp_recv");
                stop_requested = 1;
                break;
            }
            if (res == 0) {
                continue;
            }

            struct in_addr src_in;
            src_in.s_addr = dgram.src_ip_net;
            inet_ntop(AF_INET, &src_in, ip_str, sizeof(ip_str));

            if (dgram.pkt_type == PKT_CLOSE) {
                int removed = client_table_remove(&clients, dgram.src_ip_net, dgram.src_port);
                printf("SERVER: клиент %s:%u отключился — счётчик %s (активных клиентов: %zu).\n",
                       ip_str, (unsigned int)dgram.src_port,
                       removed ? "сброшен" : "не найден",
                       clients.active_clients);
                continue;
            }

            if (dgram.pkt_type == PKT_DATA) {
                uint64_t seq = 0;
                if (client_table_next_seq(&clients, dgram.src_ip_net, dgram.src_port, &seq) == -1) {
                    continue;
                }

                int written = snprintf(reply_buf, sizeof(reply_buf), "%s %lu",
                                       dgram.payload, (unsigned long)seq);
                if (written < 0 || (size_t)written >= sizeof(reply_buf)) {
                    fprintf(stderr, "SERVER: слишком длинный ответ для %s:%u.\n",
                            ip_str, (unsigned int)dgram.src_port);
                    continue;
                }

                printf("SERVER: от %s:%u получено \"%s\" -> ответ \"%s\"\n",
                       ip_str, (unsigned int)dgram.src_port, dgram.payload, reply_buf);

                if (raw_udp_send(raw_fd, server_port, dgram.src_ip_net, dgram.src_port,
                                 PKT_DATA, reply_buf, (size_t)written + 1U) == -1) {
                    if (errno != EINTR) {
                        perror("server: raw_udp_send");
                    }
                }
            }
        }
    }

    printf("\nSERVER: завершение работы, очистка таблицы клиентов...\n");
    client_table_free(&clients); // отчистка памяти при завершении работы
    close(raw_fd);
    return 0;
}