#define _POSIX_C_SOURCE 200809L

#include "client.h"
#include "protocol.h"
#include "net_tcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <poll.h>

typedef struct IncomingFile{ // Таблица загрузки полученного файла от пользователя для изоляции получения файла от других сообщений
    int      active; // Флаг занятости слота
    uint32_t sender_id; // Идентификатор отправителя
    FILE    *fp; // Буферизованный файловый поток  
    uint64_t expected_size; // Ожидаемый размер файла
    uint64_t received_size; // Счётчик полученных байт
    char     saved_name[MAX_FILENAME_LEN + MAX_NICK_LEN + 16]; // Итоговое имя полученного файла
} IncomingFile;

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
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы poll() прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("client: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* Извлекает безопасное базовое имя файла без директорий (защита от Path Traversal) */
static void extract_safe_basename(const char *path, char *out_name, size_t out_size) {
    const char *slash = strrchr(path, '/');
    const char *base = (slash != NULL) ? (slash + 1) : path;

    if (base[0] == '\0' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
        snprintf(out_name, out_size, "received_file.bin");
        return;
    }

    snprintf(out_name, out_size, "%s", base);
    for (size_t i = 0; out_name[i] != '\0'; i++) {
        if (out_name[i] == '/') {
            out_name[i] = '_';
        }
    }
}

/* Проверка нет ли загрузки от этого абонента */
static IncomingFile *find_rx_file(IncomingFile *rx_files, uint32_t sender_id) { 
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (rx_files[i].active && rx_files[i].sender_id == sender_id) {
            return &rx_files[i];
        }
    }
    return NULL;
}

/* Выделение и подготовка слота таблицы для получения файла */
static IncomingFile *alloc_rx_file(IncomingFile *rx_files, uint32_t sender_id) {
    IncomingFile *existing = find_rx_file(rx_files, sender_id); // Проверка нет ли загрузки от этого отправителся 
    if (existing != NULL) { //Если найдено, старый файл закрывается через fclose(existing->fp), структура зануляется memset() и возвращается для повторного использования.
        if (existing->fp != NULL) {
            fclose(existing->fp);
        }
        memset(existing, 0, sizeof(*existing));
        return existing;
    }

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!rx_files[i].active) {
            return &rx_files[i];
        }
    }
    return NULL;
}

/* Отправка локального файла всем участникам через сервер */
static int send_file_to_chat(int sock_fd, const char *filepath) {
    FILE *fp = fopen(filepath, "rb"); // Открытие файла для записи  
    if (fp == NULL) {
        perror("client: не удалось открыть файл для отправки");
        return 0; /* Не разрываем сессию чата при опечатке в пути */
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        perror("client: fseek");
        fclose(fp);
        return 0;
    }
    long fsize_long = ftell(fp);
    if (fsize_long < 0) {
        perror("client: ftell");
        fclose(fp);
        return 0;
    }
    rewind(fp);

    uint64_t file_size = (uint64_t)fsize_long;
    char safe_name[MAX_FILENAME_LEN];
    extract_safe_basename(filepath, safe_name, sizeof(safe_name));

    /* 1. Отправляем заголовок начала передачи: [file_size: 8B][filename\0] */
    uint8_t meta_buf[8 + MAX_FILENAME_LEN];
    pack_u64(meta_buf, file_size);
    size_t fname_len = strlen(safe_name) + 1;
    memcpy(meta_buf + 8, safe_name, fname_len);

    if (tcp_send_frame(sock_fd, PKT_FILE_BEGIN, meta_buf, (uint32_t)(8 + fname_len)) == -1) {
        fclose(fp);
        return -1;
    }

    /* 2. Потоково читаем файл блоками по FILE_CHUNK_SIZE и отправляем на сервер */
    uint8_t chunk_buf[FILE_CHUNK_SIZE];
    size_t bytes_read;
    while ((bytes_read = fread(chunk_buf, 1, sizeof(chunk_buf), fp)) > 0) {
        if (tcp_send_frame(sock_fd, PKT_FILE_CHUNK, chunk_buf, (uint32_t)bytes_read) == -1) {
            fclose(fp);
            return -1;
        }
    }

    int read_err = ferror(fp);
    fclose(fp);
    if (read_err) {
        fprintf(stderr, "[Система]: ошибка чтения файла '%s'.\n", filepath);
        return 0;
    }

    /* 3. Отправляем маркер завершения файла */
    if (tcp_send_frame(sock_fd, PKT_FILE_END, NULL, 0) == -1) {
        return -1;
    }

    printf("[Система]: файл '%s' (%lu байт) успешно отправлен в чат.\n",
           safe_name, (unsigned long)file_size);
    return 0;
}

static void handle_server_frame(uint8_t type, uint8_t *payload, uint32_t len,
                                IncomingFile *rx_files) {
    if (len < 4) {
        return;
    }
    uint32_t sender_id = unpack_u32(payload); //Приведение полученного фрейма к удобному для чтения виду 

    if (type == PKT_JOIN) { // Сообщение о новом пользователе 
        payload[len - 1] = '\0';
        const char *nick = (const char *)(payload + 4);
        printf("\r\033[K[Сеть]: к чату подключился новый участник '%s'\n> ", nick);
        fflush(stdout);
    } else if (type == PKT_LEAVE) { // Сообщение о отключении пользователся 
        payload[len - 1] = '\0';
        const char *nick = (const char *)(payload + 4);

        /* Если отправитель оборвал передачу файла на полпути — закрываем незавершённый файл */
        IncomingFile *rx = find_rx_file(rx_files, sender_id);
        if (rx != NULL) {
            if (rx->fp != NULL) {
                fclose(rx->fp);
            }
            printf("\r\033[K[Файл]: передача '%s' прервана (отправитель вышел).\n", rx->saved_name);
            memset(rx, 0, sizeof(*rx));
        }

        printf("\r\033[K[Сеть]: участник '%s' вышел из сети\n> ", nick);
        fflush(stdout);
    } else if (type == PKT_MSG) { // Получене сообщения от пользователя 
        payload[len - 1] = '\0';
        const char *nick = (const char *)(payload + 4); // Отделение имени пользователя
        size_t nick_len = strlen(nick) + 1;
        if (4 + nick_len >= len) {
            return;
        }
        const char *text = (const char *)(payload + 4 + nick_len); // Отделение полученного сообщения 

        printf("\r\033[K[%s]: %s\n> ", nick, text);
        fflush(stdout);
    } else if (type == PKT_FILE_BEGIN) { //Получене метаданных о файле
        /* [sender_id: 4B][file_size: 8B][nick\0][filename\0] */
        if (len <= 12) {
            return;
        }
        payload[len - 1] = '\0';
        uint64_t file_size = unpack_u64(payload + 4); //Приведение фрейма к необходимому виду
        const char *nick = (const char *)(payload + 12); // Имя отправителя файла 
        size_t nick_len = strlen(nick) + 1;
        if (12 + nick_len >= len) {
            return;
        }

        char safe_fname[MAX_FILENAME_LEN];
        extract_safe_basename((const char *)(payload + 12 + nick_len), safe_fname, sizeof(safe_fname)); // Извлечение Чистого имени файла без пути 

        IncomingFile *rx = alloc_rx_file(rx_files, sender_id); //Выделение слота для получения файла 
        if (rx == NULL) {
            return;
        }

        snprintf(rx->saved_name, sizeof(rx->saved_name), "recv_%s_%s", nick, safe_fname);
        rx->fp = fopen(rx->saved_name, "wb"); // Создание файла для записи
        if (rx->fp == NULL) {
            perror("\nclient: не удалось создать принимаемый файл");
            return;
        }

        rx->active        = 1;
        rx->sender_id     = sender_id;
        rx->expected_size = file_size;
        rx->received_size = 0;

        printf("\r\033[K[Файл]: '%s' отправляет файл '%s' (%lu байт)...\n> ",
               nick, safe_fname, (unsigned long)file_size);
        fflush(stdout);
    } else if (type == PKT_FILE_CHUNK) { // Получение данных файла
        IncomingFile *rx = find_rx_file(rx_files, sender_id);// Поиск открытого слота записи
        if (rx == NULL || rx->fp == NULL) {
            return;
        }
        uint32_t data_len = len - 4;
        if (data_len > 0) {
            size_t written = fwrite(payload + 4, 1, data_len, rx->fp); // Запись полученого массива байт
            rx->received_size += (uint64_t)written;
        }
    } else if (type == PKT_FILE_END) { // Завершение записи файла
        IncomingFile *rx = find_rx_file(rx_files, sender_id); //Поиск открытого слота
        if (rx == NULL) {
            return;
        }
        if (rx->fp != NULL) { //Закрытие потока записи
            fclose(rx->fp);
            rx->fp = NULL;
        }
        printf("\r\033[K[Файл]: файл сохранён как '%s' (%lu / %lu байт).\n> ",
               rx->saved_name,
               (unsigned long)rx->received_size,
               (unsigned long)rx->expected_size);
        fflush(stdout);
        memset(rx, 0, sizeof(*rx));
    }
}

int client_run(const char *server_ip, uint16_t port, const char *nickname) {
    if (setup_signals() == -1) {
        return -1;
    }

    int sock_fd = tcp_client_connect(server_ip, port); // Подключение к серверу 
    if (sock_fd == -1) {
        return -1;
    }

    /* Регистрируемся на сервере, отправляя свой ник */
    if (tcp_send_frame(sock_fd, PKT_JOIN, nickname, (uint32_t)(strlen(nickname) + 1)) == -1) {
        perror("client: send PKT_JOIN");
        close(sock_fd);
        return -1;
    }

    printf("Подключено к серверу %s:%u под ником '%s' (мультиплексирование: poll).\n",
           server_ip, (unsigned int)port, nickname);
    printf("Команды: /sendfile <путь> — отправить файл всем | /exit — выход\n> ");
    fflush(stdout);

    struct pollfd pfds[2]; // Инициация мультиплексирования
    pfds[0].fd = STDIN_FILENO; // Событие на ввод пользователся
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = sock_fd; // Событие на получение пакета от сервера 
    pfds[1].events = POLLIN;
    pfds[1].revents = 0;

    IncomingFile rx_files[MAX_CLIENTS];
    memset(rx_files, 0, sizeof(rx_files));

    uint8_t recv_buf[MAX_PAYLOAD_SIZE];
    char input_buf[MAX_TEXT_LEN];
    int server_closed = 0;

    while (!stop_requested) {
        int poll_res = poll(pfds, 2, -1);
        if (poll_res == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("client: poll");
            break;
        }

        /* 1. Входящие данные от сервера */
        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            uint8_t pkt_type = 0;
            uint32_t pkt_len = 0;
            int res = tcp_recv_frame(sock_fd, &pkt_type, recv_buf, sizeof(recv_buf), &pkt_len); // Получение фрейма от сервера
            if (res == 0) {
                printf("\r\033[K[Система]: сервер закрыл соединение.\n");
                server_closed = 1;
                break;
            }
            if (res < 0) {
                if (!stop_requested) {
                    perror("\nclient: ошибка приёма от сервера");
                }
                server_closed = 1;
                break;
            }

            handle_server_frame(pkt_type, recv_buf, pkt_len, rx_files); // Парсинг полученного фрейма
        }

        /* 2. Ввод пользователя с клавиатуры */
        if (!stop_requested && (pfds[0].revents & POLLIN)) {
            if (fgets(input_buf, sizeof(input_buf), stdin) == NULL) {
                if (!stop_requested && feof(stdin)) {
                    printf("\n[Система]: получен EOF, отключение.\n");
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

            if (strcmp(input_buf, "/exit") == 0) { // Ввод команды пользователем для выхода из программы
                printf("[Система]: выход из чата.\n");
                break;
            }

            if (strncmp(input_buf, "/sendfile ", 10) == 0) { // Ввод команды пользователем для отправки файла /sendfile <путь>
                const char *filepath = input_buf + 10; // Отделене пути файла от команды 
                while (*filepath == ' ') {
                    filepath++;
                }
                if (*filepath == '\0') { // Если пууть к файлу не указан
                    fprintf(stderr, "Использование: /sendfile <путь_к_файлу>\n");
                } else if (send_file_to_chat(sock_fd, filepath) == -1) { // Отправка файла
                    fprintf(stderr, "[Система]: соединение с сервером потеряно при отправке файла.\n");
                    server_closed = 1;
                    break;
                }
            } else if (input_buf[0] != '\0') { // Отправка обычных сообщений
                if (tcp_send_frame(sock_fd, PKT_MSG, input_buf, (uint32_t)(strlen(input_buf) + 1)) == -1) { // Отправка сообщения
                    fprintf(stderr, "[Система]: соединение с сервером потеряно.\n");
                    server_closed = 1;
                    break;
                }
            }

            printf("> ");
            fflush(stdout);
        }
    }

    if (stop_requested) {
        printf("\n[Система]: получен сигнал SIGINT, отключение...\n");
    }

    if (!server_closed) {
        tcp_send_frame(sock_fd, PKT_LEAVE, NULL, 0);
    }

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (rx_files[i].active && rx_files[i].fp != NULL) {
            fclose(rx_files[i].fp);
        }
    }

    close(sock_fd);
    return 0;
}