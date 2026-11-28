#define _POSIX_C_SOURCE 200809L

#include "net_tcp.h"
#include "protocol.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* Игнорируем сигнал SIGPIPE (при записи в закрытый сокет) */
int tcp_ignore_sigpipe(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGPIPE, &sa, NULL) == -1) {
        perror("tcp_ignore_sigpipe: sigaction");
        return -1;
    }
    return 0;
}

/* Создаёт TCP-сокет, привязывает его к указанному порту и начинает прослушивание входящих соединений */
int tcp_server_listen(uint16_t port, int backlog) {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);// Создаём TCP-сокет (IPv4, потоковый)
    if (listen_fd == -1) {
        perror("tcp_server_listen: socket");
        return -1;
    }

    /* Позволяет перезапустить сервер сразу после остановки без ожидания TIME_WAIT */
    int reuse = 1;
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == -1) { // Устанавливаем опцию SO_REUSEADDR, чтобы можно было повторно использовать адрес сокета
        perror("tcp_server_listen: setsockopt SO_REUSEADDR");
        close(listen_fd);
        return -1;
    }

    struct sockaddr_in addr; // Структура для хранения адреса сокета (IPv4, порт, IP-адрес)
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET; // Указываем, что это IPv4-адрес
    addr.sin_addr.s_addr = htonl(INADDR_ANY); // Привязываем сокет к любому доступному IP-адресу на локальной машине
    addr.sin_port        = htons(port); // Преобразуем порт в сетевой порядок байтов (big-endian) и устанавливаем его в структуру адреса

    if (bind(listen_fd, (const struct sockaddr *)&addr, sizeof(addr)) == -1) { // Привязываем сокет к указанному адресу и порту
        perror("tcp_server_listen: bind");
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, backlog) == -1) { // Начинаем прослушивание входящих соединений с указанной длиной очереди (backlog)
        perror("tcp_server_listen: listen");
        close(listen_fd);
        return -1;
    }

    return listen_fd; // Возвращаем файловый дескриптор слушающего сокета, готового принимать входящие соединения
}

/* Создаёт TCP-сокет и подключается к указанному серверу по IP и порту*/
int tcp_client_connect(const char *server_ip, uint16_t port) { 
    if (server_ip == NULL) {
        return -1;
    }

    int sock_fd = socket(AF_INET, SOCK_STREAM, 0); // Создаём TCP-сокет (IPv4, потоковый)
    if (sock_fd == -1) {
        perror("tcp_client_connect: socket");
        return -1;
    }

    struct sockaddr_in srv_addr; // Структура для хранения адреса сервера (IPv4, порт, IP-адрес)
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET; // Указываем, что это IPv4-адрес
    srv_addr.sin_port   = htons(port); // Преобразуем порт в сетевой порядок байтов (big-endian) и устанавливаем его в структуру адреса

    int pton_res = inet_pton(AF_INET, server_ip, &srv_addr.sin_addr); // Преобразуем строковый IPv4-адрес в бинарный формат и сохраняем его в структуре адреса
    if (pton_res <= 0) {
        if (pton_res == 0) {
            fprintf(stderr, "Ошибка: некорректный IPv4-адрес сервера '%s'.\n", server_ip);
        } else {
            perror("tcp_client_connect: inet_pton");
        }
        close(sock_fd);
        return -1;
    }

    if (connect(sock_fd, (const struct sockaddr *)&srv_addr, sizeof(srv_addr)) == -1) { // Подключаемся к серверу по указанному адресу и порту
        perror("tcp_client_connect: connect");
        close(sock_fd);
        return -1;
    }

    return sock_fd; // Возвращаем файловый дескриптор подключённого сокета, готового к обмену данными с сервером
}

/* Гарантированная отправка ровно len байтов из потокового сокета */
static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *ptr = (const uint8_t *)buf; // Указатель на данные, которые нужно отправить
    size_t total_sent = 0;

    while (total_sent < len) { // Пока не отправлено всё количество байтов, продолжаем отправку
        ssize_t n = send(fd, ptr + total_sent, len - total_sent, 0); // Отправляем оставшиеся данные в сокет
        if (n <= 0) {
            if (n == -1 && errno == EINTR) {
                continue;
            }
            return -1;
        }
        total_sent += (size_t)n; // Увеличиваем счётчик отправленных байтов на количество успешно отправленных
    }
    return 0;
}

/* Гарантированное чтение ровно len байтов из потокового сокета.
 * Возвращает: 1 — успех, 0 — штатное закрытие соединения (EOF), -1 — ошибка */
static int recv_all(int fd, void *buf, size_t len) {
    uint8_t *ptr = (uint8_t *)buf; // Указатель на буфер, в который будут записаны принятые данные
    size_t total_recv = 0; // Счётчик уже принятых байтов

    while (total_recv < len) {
        ssize_t n = recv(fd, ptr + total_recv, len - total_recv, 0); // Читаем данные из сокета в буфер, начиная с позиции после уже принятых байтов
        if (n == 0) {
            return 0; /* Удалённая сторона закрыла соединение */
        }
        if (n < 0) {
            if (errno == EINTR) {
                return -1;
            }
            return -1;
        }
        total_recv += (size_t)n;
    }
    return 1;
}
/* Отправляет фрейм в потоковом сокете: [type: 1B][payload_len: 4B][payload: payload_len B] */
int tcp_send_frame(int fd, uint8_t type, const void *payload, uint32_t payload_len) { 
    if (payload_len > MAX_PAYLOAD_SIZE) {
        return -1;
    }

    PacketHeader hdr;  // Создаём заголовок фрейма, который будет содержать тип пакета и длину полезной нагрузки
    memset(&hdr, 0, sizeof(hdr));
    hdr.type        = type; // Устанавливаем тип пакета в заголовке фрейма
    hdr.payload_len = htonl(payload_len); // Преобразуем длину полезной нагрузки в сетевой порядок байтов (big-endian) и устанавливаем её в заголовке фрейма

    if (send_all(fd, &hdr, sizeof(hdr)) == -1) { // Отправляем заголовок фрейма в сокет, используя функцию send_all для гарантированной отправки всех байтов заголовка
        return -1;
    }
    if (payload_len > 0 && payload != NULL) { // Если есть полезная нагрузка, отправляем её в сокет
        if (send_all(fd, payload, payload_len) == -1) {
            return -1;
        }
    }
    return 0;
}

/* Принимает фрейм из потокового сокета: [type: 1B][payload_len: 4B][payload: payload_len B] */
int tcp_recv_frame(int fd, uint8_t *out_type, void *payload_buf, uint32_t max_buf, uint32_t *out_len) {
    PacketHeader hdr; // Создаём заголовок фрейма, который будет использоваться для чтения типа пакета и длины полезной нагрузки
    int hdr_res = recv_all(fd, &hdr, sizeof(hdr)); // Читаем заголовок фрейма из сокета, используя функцию recv_all для гарантированного чтения всех байтов заголовка
    if (hdr_res <= 0) {
        return hdr_res; /* 0 = EOF, -1 = ошибка или EINTR */
    }

    uint32_t len = ntohl(hdr.payload_len); // Преобразуем длину полезной нагрузки из сетевого порядка байтов (big-endian) в порядок байтов хоста (little-endian) и сохраняем её в переменной len
    if (len > max_buf) {
        fprintf(stderr, "Ошибка протокола: превышен размер фрейма (%u > %u).\n", len, max_buf);
        return -1;
    }

    if (len > 0) { // Если длина полезной нагрузки больше нуля, читаем полезную нагрузку из сокета в буфер payload_buf
        int body_res = recv_all(fd, payload_buf, len);
        if (body_res <= 0) {
            return -1; /* Обрыв соединения посередине пакета */
        }
    }

    if (out_type != NULL) { // Если указатель out_type не равен NULL, записываем тип пакета из заголовка фрейма в переменную, на которую указывает out_type
        *out_type = hdr.type;
    }
    if (out_len != NULL) { // Если указатель out_len не равен NULL, записываем длину полезной нагрузки в переменную, на которую указывает out_len
        *out_len = len;
    }
    return 1;
}