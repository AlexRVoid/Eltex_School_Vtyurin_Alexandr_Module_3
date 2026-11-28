#define _POSIX_C_SOURCE 200809L

#include "server.h"
#include "protocol.h"
#include "net_tcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

typedef struct ClientSlot{
    int      active; /* (1 — активен, 0 — неактивен) */
    int      fd; /* Дескриптор сокета клиента */
    uint32_t id; /* Идентификатор клиента */
    int      joined; /* (1 — зарегистрирован, 0 — не зарегистрирован) */
    char     nick[MAX_NICK_LEN]; /* Никнейм клиента */
    char     ip_str[INET_ADDRSTRLEN]; /* Строковое представление IP-адреса клиента */
} ClientSlot;

static volatile sig_atomic_t stop_requested = 0;

static void handle_sigint(int sig) {
    (void)sig;
    stop_requested = 1;
}

static int setup_signals(void) {
    if (tcp_ignore_sigpipe() == -1) {
        return -1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы epoll_wait прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("server: sigaction SIGINT");
        return -1;
    }
    return 0;
}

static ClientSlot *find_client_by_fd(ClientSlot *clients, int fd) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].fd == fd) {
            return &clients[i];
        }
    }
    return NULL;
}

static ClientSlot *alloc_client_slot(ClientSlot *clients) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i].active) {
            return &clients[i];
        }
    }
    return NULL;
}

/* Рассылает фрейм всем активным зарегистрированным клиентам, кроме sender_fd */
static void broadcast_frame(ClientSlot *clients, int epoll_fd, int sender_fd,
                            uint8_t type, const void *payload, uint32_t payload_len) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].joined && clients[i].fd != sender_fd) {
            if (tcp_send_frame(clients[i].fd, type, payload, payload_len) == -1) { //Отправка фрейма пользователю 
                /* Если клиент отвалился при отправке, закрываем его сокет */
                epoll_ctl(epoll_fd, EPOLL_CTL_DEL, clients[i].fd, NULL);
                close(clients[i].fd);
                clients[i].active = 0;
                clients[i].joined = 0;
            }
        }
    }
}

/* Удаляет клиента из epoll, закрывает сокет и оповещает остальных участников */
static void disconnect_client(ClientSlot *clients, int epoll_fd, ClientSlot *cli) {
    int old_fd = cli->fd;
    int was_joined = cli->joined;
    uint32_t old_id = cli->id;
    char old_nick[MAX_NICK_LEN];
    char old_ip[INET_ADDRSTRLEN];

    snprintf(old_nick, sizeof(old_nick), "%s", cli->nick);
    snprintf(old_ip, sizeof(old_ip), "%s", cli->ip_str);

    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, old_fd, NULL); // Удаление дескриптора epoll
    close(old_fd); // Закрытие дескриптора 
    memset(cli, 0, sizeof(*cli));
    cli->fd = -1;

    if (was_joined) {
        printf("SERVER: участник '%s' (id=%u, %s) отключился.\n", old_nick, old_id, old_ip);

        uint8_t out_buf[4 + MAX_NICK_LEN];
        pack_u32(out_buf, old_id);
        size_t nick_len = strlen(old_nick) + 1;
        memcpy(out_buf + 4, old_nick, nick_len);

        broadcast_frame(clients, epoll_fd, -1, PKT_LEAVE, out_buf, (uint32_t)(4 + nick_len)); //отправка сообщения о отключение клиента
    } else {
        printf("SERVER: соединение с %s закрыто до регистрации.\n", old_ip);
    }
}

static void handle_client_packet(ClientSlot *clients, int epoll_fd, ClientSlot *cli,
                                 uint8_t type, uint8_t *payload, uint32_t len) {
    uint8_t relay_buf[MAX_PAYLOAD_SIZE]; // 

    if (type == PKT_JOIN) { // Регистрация клиента
        if (cli->joined || len == 0 || len > MAX_NICK_LEN) {
            disconnect_client(clients, epoll_fd, cli);
            return;
        }
        payload[len - 1] = '\0';
        snprintf(cli->nick, sizeof(cli->nick), "%s", (char *)payload); // Запись ника клиента 
        cli->joined = 1;

        printf("SERVER: участник '%s' (id=%u, %s) вошёл в чат.\n",
               cli->nick, cli->id, cli->ip_str);

        /* Формируем пакет рассылки: [sender_id: 4B][nick\0] */
        pack_u32(relay_buf, cli->id); // Формирует пакет для рассылки другим пользователям
        size_t nick_len = strlen(cli->nick) + 1;
        memcpy(relay_buf + 4, cli->nick, nick_len); //Записывает в буфер для отправки, id и ник нового клиента

        broadcast_frame(clients, epoll_fd, cli->fd, PKT_JOIN, relay_buf, (uint32_t)(4 + nick_len)); // Отправка сообщения о новом клиенте всем зарегестрированным пользователям 
        return;
    }

    if (!cli->joined) {
        disconnect_client(clients, epoll_fd, cli);
        return;
    }

    if (type == PKT_LEAVE) { // Отключение клиента
        disconnect_client(clients, epoll_fd, cli);
    } else if (type == PKT_MSG) {
        if (len == 0 || len > MAX_TEXT_LEN) {
            return;
        }
        payload[len - 1] = '\0';
        printf("SERVER: [%s]: %s\n", cli->nick, (char *)payload);

        /* Формируем пакет рассылки: [sender_id: 4B][nick\0][text\0] */
        pack_u32(relay_buf, cli->id);
        size_t nick_len = strlen(cli->nick) + 1;
        memcpy(relay_buf + 4, cli->nick, nick_len);
        memcpy(relay_buf + 4 + nick_len, payload, len);

        broadcast_frame(clients, epoll_fd, cli->fd, PKT_MSG, relay_buf,
                        (uint32_t)(4 + nick_len + len));
    } else if (type == PKT_FILE_BEGIN) { // Метаданные передаваемого файла
        /* Входящий пакет от клиента: [file_size: 8B][filename\0] */
        if (len <= 8 || len > 8 + MAX_FILENAME_LEN) {
            return;
        }
        payload[len - 1] = '\0';
        uint64_t file_size = unpack_u64(payload);
        const char *filename = (const char *)(payload + 8);

        printf("SERVER: '%s' начал передачу файла '%s' (%lu байт).\n",
               cli->nick, filename, (unsigned long)file_size);

        /* Пакет рассылки: [sender_id: 4B][file_size: 8B][nick\0][filename\0] */
        pack_u32(relay_buf, cli->id);
        pack_u64(relay_buf + 4, file_size);
        size_t nick_len = strlen(cli->nick) + 1;
        size_t fname_len = strlen(filename) + 1;
        memcpy(relay_buf + 12, cli->nick, nick_len);
        memcpy(relay_buf + 12 + nick_len, filename, fname_len);

        broadcast_frame(clients, epoll_fd, cli->fd, PKT_FILE_BEGIN, relay_buf,
                        (uint32_t)(12 + nick_len + fname_len));
    } else if (type == PKT_FILE_CHUNK) { //Блок данных файла
        if (len == 0 || len > FILE_CHUNK_SIZE) {
            return;
        }
        /* Пакет рассылки: [sender_id: 4B][chunk_bytes] */
        pack_u32(relay_buf, cli->id);
        memcpy(relay_buf + 4, payload, len);

        broadcast_frame(clients, epoll_fd, cli->fd, PKT_FILE_CHUNK, relay_buf, 4 + len);
    } else if (type == PKT_FILE_END) { //Маркер завершения передачи файла
        printf("SERVER: '%s' завершил передачу файла.\n", cli->nick);
        pack_u32(relay_buf, cli->id);
        broadcast_frame(clients, epoll_fd, cli->fd, PKT_FILE_END, relay_buf, 4);
    }
}

int server_run(uint16_t port) {
    if (setup_signals() == -1) {
        return -1;
    }

    int listen_fd = tcp_server_listen(port, 16); // Создаём слушающий TCP-сокет на указанном порту с очередью подключений длиной 16
    if (listen_fd == -1) {
        return -1;
    }

    int epoll_fd = epoll_create1(0); // Создаём epoll-дескриптор для мультиплексирования событий на сокетах
    if (epoll_fd == -1) {
        perror("server: epoll_create1");
        close(listen_fd);
        return -1;
    }

    struct epoll_event ev; // Создаём структуру epoll_event для регистрации слушающего сокета в epoll
    memset(&ev, 0, sizeof(ev));
    ev.events  = EPOLLIN; // Устанавливаем флаг EPOLLIN, чтобы получать уведомления о готовности к чтению на слушающем сокете
    ev.data.fd = listen_fd; // Устанавливаем дескриптор слушающего сокета в поле data.fd структуры epoll_event

    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, listen_fd, &ev) == -1) { // Регистрируем слушающий сокет в epoll для отслеживания событий готовности к чтению
        perror("server: epoll_ctl listen_fd");
        close(epoll_fd);
        close(listen_fd);
        return -1;
    }

    ClientSlot clients[MAX_CLIENTS]; // Создаём массив структур ClientSlot для хранения информации о подключённых клиентах
    memset(clients, 0, sizeof(clients));
    for (int i = 0; i < MAX_CLIENTS; i++) {// Инициализируем массив клиентов, устанавливая все слоты как неактивные
        clients[i].fd = -1;
    }

    uint32_t next_client_id = 1; // Инициализируем идентификатор следующего клиента, который будет присвоен при подключении нового клиента
    struct epoll_event events[MAX_CLIENTS + 1]; // Создаём массив структур epoll_event для хранения событий, которые будут возвращены функцией epoll_wait
    uint8_t recv_buf[MAX_PAYLOAD_SIZE]; // Создаём буфер для приёма данных от клиентов, размер которого соответствует максимальному размеру полезной нагрузки фрейма

    printf("SERVER: запущен на порту %u (механизм мультиплексирования: epoll).\n",
           (unsigned int)port);
    printf("SERVER: ожидание подключений (остановка: Ctrl+C)...\n");

    while (!stop_requested) {
        int nfds = epoll_wait(epoll_fd, events, MAX_CLIENTS + 1, -1); //Погружение в сон, до сетевой активности
        if (nfds == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("server: epoll_wait");
            break;
        }

        for (int i = 0; i < nfds; i++) {
            int active_fd = events[i].data.fd; //Дескриптор текущего соединения

            /* 1. Новое входящее TCP-соединение на слушающем сокете */
            if (active_fd == listen_fd) { // Новое сетевое соединение
                struct sockaddr_in cli_addr; // 
                socklen_t cli_len = sizeof(cli_addr);
                int conn_fd = accept(listen_fd, (struct sockaddr *)&cli_addr, &cli_len); //Персональный сокет новой сессии
                if (conn_fd == -1) {
                    if (errno != EINTR) {
                        perror("server: accept");
                    }
                    continue;
                }

                ClientSlot *slot = alloc_client_slot(clients); // Выделение места под новое подключение, если все слоты заняты, разрывает соединение с новым клиентом
                if (slot == NULL) {
                    fprintf(stderr, "SERVER: достигнут лимит клиентов (%d), отказ.\n", MAX_CLIENTS);
                    close(conn_fd);
                    continue;
                }

                struct epoll_event cli_ev; // Экземпляр нового события
                memset(&cli_ev, 0, sizeof(cli_ev));
                cli_ev.events  = EPOLLIN;
                cli_ev.data.fd = conn_fd;

                if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, conn_fd, &cli_ev) == -1) { // Подписка нового сокета на события в ядре
                    perror("server: epoll_ctl add client");
                    close(conn_fd);
                    continue;
                }

                slot->active = 1; // Пометка занятого слота
                slot->fd     = conn_fd; // Помечаем слот занятым
                slot->id     = next_client_id++; // Уникальный порядковый идентификатор клиента
                slot->joined = 0; //Клиент не зарегистрирован
                inet_ntop(AF_INET, &cli_addr.sin_addr, slot->ip_str, sizeof(slot->ip_str)); // Переводим 32-битный IPv4-адрес клиента в текстовую строку для серверных логов
                continue;
            }

            /* 2. Данные или разрыв соединения на клиентском сокете */
            ClientSlot *cli = find_client_by_fd(clients, active_fd); // Находим клиента
            if (cli == NULL) {
                continue;
            }

            if (events[i].events & (EPOLLERR | EPOLLHUP)) { // Обработка ошибок и обрыва канала
                disconnect_client(clients, epoll_fd, cli);
                continue;
            }

            if (events[i].events & EPOLLIN) { // Читаем фрейм присланный клиентом
                uint8_t pkt_type = 0;
                uint32_t pkt_len = 0;
                int res = tcp_recv_frame(cli->fd, &pkt_type, recv_buf, sizeof(recv_buf), &pkt_len); // Вычитывает заголовок фрейма и отделяет длинну полезной нагрузки
                if (res <= 0) { // Если клиент закрыл сокет
                    disconnect_client(clients, epoll_fd, cli);
                } else { // Обработка пакета
                    handle_client_packet(clients, epoll_fd, cli, pkt_type, recv_buf, pkt_len);
                }
            }
        }
    }

    printf("\nSERVER: завершение работы, закрытие всех соединений...\n");
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].fd != -1) {
            close(clients[i].fd);
        }
    }
    close(epoll_fd);
    close(listen_fd);
    return 0;
}