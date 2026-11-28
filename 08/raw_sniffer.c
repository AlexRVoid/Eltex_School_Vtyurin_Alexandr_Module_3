#define _DEFAULT_SOURCE

#include "raw_sniffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <net/if.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>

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
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы recvfrom() сразу прерывался по EINTR */

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("sniffer: sigaction SIGINT");
        return -1;
    }
    return 0;
}

/* Безопасная инициализация динамического массива перехваченных пакетов перед началом работы */
void capture_list_init(CaptureList *list) {
    if (list != NULL) {
        list->items    = NULL;
        list->count    = 0;
        list->capacity = 0;
    }
}

/* Освобождение динамической памяти, выделенной под собранные пакеты. */
void capture_list_free(CaptureList *list) {
    if (list != NULL) {
        free(list->items);
        list->items    = NULL;
        list->count    = 0;
        list->capacity = 0;
    }
}

/* Добавление очередного отфильтрованного пакета в конец динамического массива CaptureList */
static int capture_list_push(CaptureList *list, const CapturedPacket *pkt) {
    if (list->count >= list->capacity) { // Проверка заполнености буфера 
        size_t new_cap = (list->capacity == 0) ? 64U : (list->capacity * 2U); //Вычисление новую емкость
        CapturedPacket *new_items = (CapturedPacket *)realloc(list->items,
                                                              new_cap * sizeof(CapturedPacket)); // Выделение памяти
        if (new_items == NULL) {
            perror("sniffer: realloc CaptureList");
            return -1;
        }
        list->items    = new_items;
        list->capacity = new_cap;
    }

    list->items[list->count] = *pkt;
    list->items[list->count].index = list->count + 1;
    list->count++;
    return 0;
}

/* расчёт точного времени (в секундах с плавающей точкой), прошедшего с момента старта захвата до прихода текущего пакета. */
static double elapsed_seconds(const struct timespec *start, const struct timespec *now) {
    double sec  = (double)(now->tv_sec - start->tv_sec);
    double nsec = (double)(now->tv_nsec - start->tv_nsec) / 1e9;
    return sec + nsec;
}

/* Формирует безопасную печатную строку из произвольной нагрузки UDP */
static void format_ascii_preview(const uint8_t *payload, size_t len, char *out, size_t out_size) {
    if (len == 0) {
        snprintf(out, out_size, "<пустая нагрузка>");
        return;
    }

    size_t j = 0;
    for (size_t i = 0; i < len && j + 1 < out_size; i++) {
        uint8_t ch = payload[i];
        if (ch == '\0') {
            break;
        }
        out[j++] = isprint(ch) ? (char)ch : '.'; //Для каждого байта проверяет isprint(ch): печатные ASCII-символы копирует как есть, а управляющие и непечатные байты заменяет на символ '.'
    }
    out[j] = '\0';
}

/* Разбор DNS-заголовка и извлечение доменного имени из первой записи Question */
static void decode_dns_payload(const uint8_t *payload, size_t len, char *out, size_t out_size) {
    if (len < 12) { // Проверяет минимальный размер заголовка DNS
        snprintf(out, out_size, "DNS (усечённый заголовок, %zu байт)", len);
        return;
    }

    /* Читает 4 двухбайтовых поля заголовка */
    uint16_t tx_id   = read_be16(payload);
    uint16_t flags   = read_be16(payload + 2);
    uint16_t qdcount = read_be16(payload + 4); // Количество вопросов
    uint16_t ancount = read_be16(payload + 6); // Количество ресурсных записей ответа
    int is_response  = (flags & 0x8000U) != 0;

    char qname[160] = "<нет имени>";
    if (qdcount > 0 && len > 12) { //Если в пакете есть хотя бы один вопрос, декодирует доменное имя из секции Question
        size_t pos = 12;
        size_t out_pos = 0;

        while (pos < len) {
            uint8_t label_len = payload[pos++];
            if (label_len == 0) {
                break; /* Корневая метка конца имени */
            }
            if ((label_len & 0xC0U) == 0xC0U) {
                break; /* Сжатый указатель DNS */
            }
            if (pos + label_len > len) {
                break;
            }
            if (out_pos > 0 && out_pos + 1 < sizeof(qname)) {
                qname[out_pos++] = '.';
            }
            for (uint8_t k = 0; k < label_len && out_pos + 1 < sizeof(qname); k++) { // Читает и декодирует доменное имя
                uint8_t ch = payload[pos + k];
                qname[out_pos++] = isprint(ch) ? (char)ch : '?';
            }
            pos += label_len;
        }
        if (out_pos > 0) {
            qname[out_pos] = '\0';
        }
    }

    snprintf(out, out_size, "DNS %s | ID=0x%04X | Вопросов=%u, Ответов=%u | Домен: %s",
             is_response ? "Ответ" : "Запрос", tx_id, qdcount, ancount, qname); // Формирует итоговую строку
}

/* Проверка и декодирование пакетов группового чата из Задания 6 */
static int match_and_decode_chat6(const uint8_t *payload, size_t len,
                                  uint16_t src_port, uint16_t dst_port, uint16_t chat_port,
                                  char *out_info, size_t info_size) {
    if (src_port != chat_port && dst_port != chat_port) { // Проверяет порты
        return 0;
    }

    char text[MAX_PACKET_LEN];
    size_t copy_len = (len < sizeof(text) - 1) ? len : (sizeof(text) - 1);
    memcpy(text, payload, copy_len); // Записывает полезную нагрузку в локальный буфер
    text[copy_len] = '\0';

    /* Проверяем сигнатуры пакетов Задания 6: "JOIN,<uid>,<nick>" / "MSG,..." / "LEAVE,..." */
    const char *prefix = NULL;
    const char *rest = NULL;

    if (strncmp(text, "JOIN,", 5) == 0) {
        prefix = "ВХОД В ЧАТ";
        rest = text + 5;
    } else if (strncmp(text, "MSG,", 4) == 0) {
        prefix = "СООБЩЕНИЕ";
        rest = text + 4;
    } else if (strncmp(text, "LEAVE,", 6) == 0) {
        prefix = "ВЫХОД ИЗ ЧАТА";
        rest = text + 6;
    } else {
        return 0; /* Пакет на том же порту, но не от программы Задания 6 */
    }

    char clean_body[MAX_SUMMARY_LEN];
    format_ascii_preview((const uint8_t *)rest, strlen(rest), clean_body, sizeof(clean_body)); // Отчищает оставшуюся часть строки
    snprintf(out_info, info_size, "[Чат Задания 6 | %s] %s", prefix, clean_body); // Формирует итоговый вывод
    return 1;
}

int sniffer_run(const SnifferConfig *cfg, CaptureList *out_list) {
    if (cfg == NULL || out_list == NULL) {
        return -1;
    }

    if (setup_signals() == -1) {
        return -1;
    }

    /* Создаём сырой сокет канального уровня (AF_PACKET) для получения Ethernet + IPv4 + UDP */
    int raw_fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_IP));
    if (raw_fd == -1) {
        if (errno == EPERM || errno == EACCES) {
            fprintf(stderr, "Ошибка: для создания SOCK_RAW требуются права суперпользователя (запустите через sudo).\n");
        } else {
            perror("sniffer: socket AF_PACKET");
        }
        return -1;
    }

    /* Если указан конкретный интерфейс (например, lo или eth0), привязываем сокет к нему */
    if (cfg->iface_name != NULL) {
        unsigned int if_idx = if_nametoindex(cfg->iface_name); // Преобразование имени интерфейса в индекс ядра
        if (if_idx == 0) {
            perror("sniffer: if_nametoindex");
            close(raw_fd);
            return -1;
        }

        struct sockaddr_ll sll; // Заполнение структуры сетевого адаптера 
        memset(&sll, 0, sizeof(sll));
        sll.sll_family   = AF_PACKET;
        sll.sll_protocol = htons(ETH_P_IP);
        sll.sll_ifindex  = (int)if_idx;

        if (bind(raw_fd, (const struct sockaddr *)&sll, sizeof(sll)) == -1) {// Привязка, чтобы перехваченные кадры передавались только с выбранного адаптера 
            perror("sniffer: bind sockaddr_ll");
            close(raw_fd);
            return -1;
        }
    }

    struct timespec start_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts); //Часы от времени начала сеанса

    printf("\nСеанс захвата UDP-сегментов запущен (интерфейс: %s).\n",
           cfg->iface_name != NULL ? cfg->iface_name : "все интерфейсы");
    printf("Для остановки захвата и формирования отчёта нажмите Ctrl+C...\n\n");

    uint8_t frame[MAX_RAW_FRAME_SIZE];
    stop_requested = 0;

    while (!stop_requested) { // Основной цикл перехвата кадров
        if (cfg->max_packets > 0 && out_list->count >= cfg->max_packets) { // Проверка лимита пакетов 
            break;
        }

        ssize_t frame_len = recvfrom(raw_fd, frame, sizeof(frame), 0, NULL, NULL); // Читает Ethernet-кадр
        if (frame_len == -1) {
            if (errno == EINTR) {
                break; /* Остановка по Ctrl+C */
            }
            perror("sniffer: recvfrom");
            break;
        }

        /* 1. Разбор заголовка Ethernet II (14 байт: 6B dst MAC + 6B src MAC + 2B EtherType) */
        if ((size_t)frame_len < 14 + 20 + 8) {
            continue;
        }
        uint16_t ether_type = read_be16(frame + 12);
        if (ether_type != ETH_P_IP) {
            continue;
        }

        /* 2. Разбор заголовка IPv4 (смещение 14) */
        const uint8_t *ip_hdr = frame + 14;
        uint8_t ip_version = (uint8_t)(ip_hdr[0] >> 4); // Извлечение версии протокола
        size_t  ip_hdr_len = (size_t)(ip_hdr[0] & 0x0FU) * 4U; // Извлечение длинны заголовка
        uint8_t ip_proto   = ip_hdr[9];

        if (ip_version != 4 || ip_hdr_len < 20 || ip_proto != IPPROTO_UDP) {
            continue; /* Отбрасываем не-IPv4 и не-UDP (TCP, ICMP и т.д.) */
        }
        if ((size_t)frame_len < 14 + ip_hdr_len + 8) { // Читает src_port, dst_port и полную длину udp_len
            continue;
        }

        /* 3. Разбор заголовка UDP (смещение 14 + ip_hdr_len) */
        const uint8_t *udp_hdr = ip_hdr + ip_hdr_len;
        uint16_t src_port = read_be16(udp_hdr);
        uint16_t dst_port = read_be16(udp_hdr + 2);
        uint16_t udp_len  = read_be16(udp_hdr + 4);

        if (udp_len < 8 || (size_t)frame_len < 14 + ip_hdr_len + udp_len) {
            continue;
        }

        const uint8_t *udp_payload = udp_hdr + 8; // Вычисляет указатель на полезную нагрузку
        size_t payload_len = (size_t)udp_len - 8U;

        /* 4. Применение выбранного пользователем фильтра */
        char info_buf[MAX_SUMMARY_LEN];
        int matched = 0;

        if (cfg->mode == FILTER_CHAT_TASK6) { // UDP пакеты из 6-го задания
            matched = match_and_decode_chat6(udp_payload, payload_len,
                                             src_port, dst_port, cfg->chat_port,
                                             info_buf, sizeof(info_buf));
        } else if (cfg->mode == FILTER_DNS) { // Для порта 53
            if (src_port == DNS_PORT || dst_port == DNS_PORT) {
                decode_dns_payload(udp_payload, payload_len, info_buf, sizeof(info_buf));
                matched = 1;
            }
        } else if (cfg->mode == FILTER_ALL_UDP) { // Все порты либо cfg->custom_port
            if (cfg->custom_port == 0 || src_port == cfg->custom_port || dst_port == cfg->custom_port) {
                char preview[160];
                format_ascii_preview(udp_payload, payload_len, preview, sizeof(preview));
                snprintf(info_buf, sizeof(info_buf), "UDP (%zu байт данных): %s", payload_len, preview);
                matched = 1;
            }
        }

        if (!matched) {
            continue;
        }

        /* 5. Сохранение метаданных захваченного сегмента */
        struct timespec now_ts;
        clock_gettime(CLOCK_MONOTONIC, &now_ts); 

        CapturedPacket pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.rel_time_sec = elapsed_seconds(&start_ts, &now_ts);
        memcpy(pkt.dst_mac, frame, 6);
        memcpy(pkt.src_mac, frame + 6, 6);

        struct in_addr s_in, d_in;
        memcpy(&s_in.s_addr, ip_hdr + 12, 4);
        memcpy(&d_in.s_addr, ip_hdr + 16, 4);
        inet_ntop(AF_INET, &s_in, pkt.src_ip, sizeof(pkt.src_ip));
        inet_ntop(AF_INET, &d_in, pkt.dst_ip, sizeof(pkt.dst_ip));

        pkt.src_port = src_port;
        pkt.dst_port = dst_port;
        pkt.udp_len  = udp_len;
        snprintf(pkt.info, sizeof(pkt.info), "%s", info_buf);

        if (capture_list_push(out_list, &pkt) == -1) {
            break;
        }

        printf("\rЗахвачено подходящих UDP-сегментов: %zu", out_list->count);
        fflush(stdout);
    }

    printf("\n\nЗахват завершён. Всего собрано пакетов: %zu.\n", out_list->count);
    close(raw_fd);
    return 0;
}