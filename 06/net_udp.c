#define _POSIX_C_SOURCE 200809L

#include "net_udp.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>

int udp_net_init(UdpChatNet *net, const char *bcast_ip, uint16_t port) {// инициализация UDP-сокета для чата
    if (net == NULL || bcast_ip == NULL) {
        return -1;
    }

    memset(net, 0, sizeof(*net)); // Инициализация структуры UdpChatNet нулями
    net->sock_fd = -1;

    /* 1. Создаём датаграммный сокет IPv4 (UDP) */
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == -1) {
        perror("udp_net_init: socket");
        return -1;
    }

    /* 2. Разрешаем отправку широковещательных (broadcast) пакетов */
    int broadcast_enable = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &broadcast_enable, sizeof(broadcast_enable)) == -1) { 
        perror("udp_net_init: setsockopt SO_BROADCAST");
        close(fd);
        return -1;
    }

    /* 3. Разрешаем повторное использование адреса/порта (удобно при перезапуске и локальном тесте) */
    int reuse_enable = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse_enable, sizeof(reuse_enable)) == -1) {
        perror("udp_net_init: setsockopt SO_REUSEADDR");
        close(fd);
        return -1;
    }
#ifdef SO_REUSEPORT // Некоторые системы поддерживают отдельный флаг SO_REUSEPORT для повторного использования порта
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &reuse_enable, sizeof(reuse_enable)) == -1) {
        perror("udp_net_init: setsockopt SO_REUSEPORT");
        close(fd);
        return -1;
    }
#endif

    /* 4. Привязываем сокет ко всем локальным интерфейсам (0.0.0.0) и выбранному порту */
    struct sockaddr_in local_addr;
    memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family      = AF_INET; // IPv4
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY); // Привязываем ко всем локальным интерфейсам
    local_addr.sin_port        = htons(port); // Привязываем к выбранному порту

    if (bind(fd, (const struct sockaddr *)&local_addr, sizeof(local_addr)) == -1) { // Привязка сокета к адресу и порту
        perror("udp_net_init: bind");
        close(fd);
        return -1;
    }

    /* 5. Формируем структуру адреса назначения для широковещательной рассылки */
    net->bcast_addr.sin_family = AF_INET; // IPv4 
    net->bcast_addr.sin_port   = htons(port); // Порт назначения (тот же, что и для привязки)
    int pton_res = inet_pton(AF_INET, bcast_ip, &net->bcast_addr.sin_addr); // Преобразуем строковый IP-адрес в бинарный формат
    if (pton_res <= 0) {
        if (pton_res == 0) {
            fprintf(stderr, "Ошибка: некорректный IPv4 broadcast-адрес '%s'.\n", bcast_ip);
        } else {
            perror("udp_net_init: inet_pton");
        }
        close(fd);
        return -1;
    }

    net->sock_fd = fd; // Сохраняем файловый дескриптор сокета в структуре UdpChatNet
    return 0;
}

int udp_net_send(const UdpChatNet *net, const char *data, size_t len) {
    if (net == NULL || net->sock_fd == -1 || data == NULL) {
        return -1;
    }

    ssize_t sent = sendto(net->sock_fd, data, len, 0,
                          (const struct sockaddr *)&net->bcast_addr,
                          sizeof(net->bcast_addr)); // Отправка данных на широковещательный адрес
    if (sent == -1) {
        return -1;
    }
    return 0;
}

ssize_t udp_net_recv(const UdpChatNet *net, char *buf, size_t buf_size, struct sockaddr_in *src_addr) {
    if (net == NULL || net->sock_fd == -1 || buf == NULL || buf_size == 0) {
        return -1;
    }

    socklen_t addr_len = sizeof(*src_addr); // Размер структуры sockaddr_in для хранения адреса источника
    if (src_addr != NULL) {
        memset(src_addr, 0, sizeof(*src_addr));
    }

    return recvfrom(net->sock_fd, buf, buf_size - 1, 0,
                    (struct sockaddr *)src_addr,
                    src_addr != NULL ? &addr_len : NULL); // Приём данных из сокета и сохранение адреса источника, если src_addr не NULL
}

void udp_net_close(UdpChatNet *net) {
    if (net != NULL && net->sock_fd != -1) {
        close(net->sock_fd);
        net->sock_fd = -1;
    }
}