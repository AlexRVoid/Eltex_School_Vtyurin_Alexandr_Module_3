#define _POSIX_C_SOURCE 200809L

#include "chat.h"
#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>
#include <arpa/inet.h>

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
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы poll() сразу прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("chat: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* Отправка служебного или текстового пакета: "<TYPE>,<UID>,<NICK>[,<TEXT>]" */
static int send_packet(const UdpChatNet *net, const char *type, uint32_t uid,
                       const char *nick, const char *text) {
    char packet[MAX_PACKET_LEN]; // Буфер для формирования пакета, который будет отправлен в сеть
    int written;

    if (text != NULL) {
        written = snprintf(packet, sizeof(packet), "%s,%u,%s,%s", type, uid, nick, text);
    } else {
        written = snprintf(packet, sizeof(packet), "%s,%u,%s", type, uid, nick);
    }

    if (written < 0 || (size_t)written >= sizeof(packet)) {
        fprintf(stderr, "[Система]: сообщение слишком длинное и не было отправлено.\n");
        return -1;
    }

    if (udp_net_send(net, packet, (size_t)written + 1) == -1) { // Отправка пакета в сеть
        if (errno != EINTR) {
            perror("chat: sendto");
        }
        return -1;
    }

    return 0;
}

/* Разбор входящей датаграммы и вывод на экран (с фильтрацией своих пакетов) */
static void handle_incoming_packet(char *raw_pkt, uint32_t my_uid, const struct sockaddr_in *src_addr) {
    char *first_comma = strchr(raw_pkt, ','); 
    if (first_comma == NULL) {
        return; /* Чужой или повреждённый UDP-пакет на этом порту */
    }
    *first_comma = '\0';
    const char *type = raw_pkt; // Тип пакета (JOIN, MSG, LEAVE)

    char *endptr = NULL;
    unsigned long sender_uid = strtoul(first_comma + 1, &endptr, 10); // Уникальный идентификатор отправителя пакета
    if (endptr == first_comma + 1 || *endptr != ',') {
        return;
    }

    /* Игнорируем собственные широковещательные пакеты, возвращённые сетевым стеком */
    if ((uint32_t)sender_uid == my_uid) {
        return;
    }

    char *nick = endptr + 1; // Никнейм отправителя пакета
    char ip_str[INET_ADDRSTRLEN] = "unknown";
    if (src_addr != NULL) { // Преобразуем бинарный IP-адрес источника пакета в строку для отображения пользователю
        inet_ntop(AF_INET, &src_addr->sin_addr, ip_str, sizeof(ip_str));
    }

    if (strcmp(type, PKT_TYPE_JOIN) == 0) { // Если это пакет о подключении нового участника
        printf("\r\033[K[Сеть]: к чату подключился новый участник '%s' (%s)\n> ", nick, ip_str);
        fflush(stdout);
    } else if (strcmp(type, PKT_TYPE_LEAVE) == 0) { // Если это пакет о выходе участника из сети
        printf("\r\033[K[Сеть]: участник '%s' (%s) вышел из сети\n> ", nick, ip_str);
        fflush(stdout);
    } else if (strcmp(type, PKT_TYPE_MSG) == 0) { // Если это пакет с текстовым сообщением
        char *third_comma = strchr(nick, ','); // Ищем третью запятую, чтобы отделить ник от текста сообщения
        if (third_comma == NULL) {
            return;
        }
        *third_comma = '\0';
        const char *text = third_comma + 1; // Текст сообщения, отправленного другим участником

        printf("\r\033[K[%s | %s]: %s\n> ", nick, ip_str, text);
        fflush(stdout);
    }
}

int chat_run(const UdpChatNet *net, const char *nickname) {
    if (net == NULL || net->sock_fd == -1 || nickname == NULL) {
        return -1;
    }

    if (setup_signals() == -1) {
        return -1;
    }

    /* Генерируем уникальный идентификатор экземпляра (PID + случайная соль) */
    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
    uint32_t my_uid = ((uint32_t)getpid() << 16) ^ ((uint32_t)rand() & 0xFFFFU); 
    if (my_uid == 0) {
        my_uid = 1;
    }

    char bcast_str[INET_ADDRSTRLEN]; // Буфер для хранения строкового представления широковещательного IP-адреса
    inet_ntop(AF_INET, &net->bcast_addr.sin_addr, bcast_str, sizeof(bcast_str)); // Преобразуем бинарный IP-адрес в строку для отображения пользователю

    printf("UDP Broadcast-чат запущен. Ник: '%s' | Адрес рассылки: %s:%u\n",
           nickname, bcast_str, (unsigned int)ntohs(net->bcast_addr.sin_port));
    printf("Введите сообщение и нажмите Enter (выход: /exit, Ctrl+D или Ctrl+C).\n");

    /* 1. При запуске оповещаем сеть о подключении нового участника */
    if (send_packet(net, PKT_TYPE_JOIN, my_uid, nickname, NULL) == -1) {
        return -1;
    }

    printf("> ");
    fflush(stdout);

    struct pollfd pfds[2]; // Массив структур для мониторинга событий ввода/вывода (stdin и UDP-сокет)
    pfds[0].fd = STDIN_FILENO; // Файловый дескриптор стандартного ввода (клавиатура)
    pfds[0].events = POLLIN; // Ожидаем события "готовность к чтению" на stdin
    pfds[0].revents = 0;

    pfds[1].fd = net->sock_fd;// Файловый дескриптор UDP-сокета
    pfds[1].events = POLLIN; // Ожидаем события "готовность к чтению" на UDP-сокете
    pfds[1].revents = 0;

    char recv_buf[MAX_PACKET_LEN]; // Буфер для приёма входящих UDP-пакетов
    char input_buf[MAX_TEXT_LEN]; // Буфер для хранения пользовательского ввода с клавиатуры

    /* 2. Асинхронный цикл приёма датаграмм и чтения клавиатуры */
    while (!stop_requested) {
        int poll_res = poll(pfds, 2, -1); // Блокируем выполнение до появления события на stdin или UDP-сокете
        if (poll_res == -1) {
            if (errno == EINTR) {
                break; /* Прервано по SIGINT */
            }
            perror("chat: poll");
            break;
        }

        /* 2.1. Входящий UDP-пакет из сети */
        if (pfds[1].revents & POLLIN) {
            struct sockaddr_in src_addr; // Структура для хранения адреса источника входящего пакета
            ssize_t bytes = udp_net_recv(net, recv_buf, sizeof(recv_buf), &src_addr); // Приём данных из UDP-сокета и сохранение адреса источника
            if (bytes > 0) { // Если успешно получен пакет, обрабатываем его
                recv_buf[bytes] = '\0';
                handle_incoming_packet(recv_buf, my_uid, &src_addr);
            } else if (bytes == -1 && errno != EINTR && errno != EAGAIN) {
                perror("\nchat: recvfrom");
            }
        }

        /* 2.2. Ввод пользователя с клавиатуры */
        if (!stop_requested && (pfds[0].revents & POLLIN)) {
            if (fgets(input_buf, sizeof(input_buf), stdin) == NULL) {
                if (!stop_requested && feof(stdin)) {
                    printf("\n[Система]: получен EOF, отключение от чата.\n");
                }
                break;
            }

            size_t len = strlen(input_buf);
            if (len > 0 && input_buf[len - 1] == '\n') {
                input_buf[len - 1] = '\0';
            } else {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF) {
                    /* очищаем остаток длинной строки */
                }
            }

            if (strcmp(input_buf, "/exit") == 0) {
                printf("[Система]: выход из чата.\n");
                break;
            }

            if (input_buf[0] != '\0') {
                send_packet(net, PKT_TYPE_MSG, my_uid, nickname, input_buf); // Отправка текстового сообщения в сеть
            }

            printf("> ");
            fflush(stdout);
        }
    }

    if (stop_requested) {
        printf("\n[Система]: получен сигнал SIGINT, отправка уведомления о выходе...\n");
    }

    /* 3. При отключении отправляем широковещательное сообщение, что узел не в сети */
    send_packet(net, PKT_TYPE_LEAVE, my_uid, nickname, NULL);

    return 0;
}