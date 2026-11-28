#define _DEFAULT_SOURCE

#include "report.h"

#include <stdio.h>

/* Возвращает текстовое описание активного режима фильтрации по значению перечисления FilterMode для шапки отчёта. */
static const char *filter_mode_name(FilterMode mode) {
    switch (mode) {
        case FILTER_CHAT_TASK6:
            return "Фильтр 1: Сообщения группового UDP-чата (Задание 6)";
        case FILTER_DNS:
            return "Фильтр 2: Протокол DNS поверх UDP (порт 53)";
        case FILTER_ALL_UDP:
        default:
            return "Фильтр 3: Все UDP-сегменты (или пользовательский порт)";
    }
}

/* Универсальный форматировщик отчёта, записывающий данные в любой переданный поток */
static void write_report_stream(FILE *out, const CaptureList *list, FilterMode mode) {
    fprintf(out, "========================================================================================\n");
    fprintf(out, "ОТЧЁТ О ПЕРЕХВАТЕ UDP-СЕГМЕНТОВ (RAW SOCKET)\n");
    fprintf(out, "Режим фильтрации : %s\n", filter_mode_name(mode));
    fprintf(out, "Всего пакетов    : %zu\n", list->count);
    fprintf(out, "========================================================================================\n");

    if (list->count == 0) {
        fprintf(out, "За время сеанса не было перехвачено ни одного подходящего UDP-сегмента.\n");
        return;
    }

    for (size_t i = 0; i < list->count; i++) {
        const CapturedPacket *p = &list->items[i];

        fprintf(out, "\n--- Пакет #%zu [Время с начала захвата: %.6f с] ---\n",
                p->index, p->rel_time_sec);
        fprintf(out, "  MAC отправителя : %02X:%02X:%02X:%02X:%02X:%02X\n",
                p->src_mac[0], p->src_mac[1], p->src_mac[2],
                p->src_mac[3], p->src_mac[4], p->src_mac[5]);
        fprintf(out, "  MAC получателя  : %02X:%02X:%02X:%02X:%02X:%02X\n",
                p->dst_mac[0], p->dst_mac[1], p->dst_mac[2],
                p->dst_mac[3], p->dst_mac[4], p->dst_mac[5]);
        fprintf(out, "  IPv4 отправителя: %s : %u\n", p->src_ip, (unsigned int)p->src_port);
        fprintf(out, "  IPv4 получателя : %s : %u\n", p->dst_ip, (unsigned int)p->dst_port);
        fprintf(out, "  Длина UDP       : %u байт (данных: %u байт)\n",
                (unsigned int)p->udp_len,
                (unsigned int)(p->udp_len >= 8 ? p->udp_len - 8 : 0));
        fprintf(out, "  Содержимое      : %s\n", p->info);
    }

    fprintf(out, "\n========================================================================================\n");
}


/* вывод собранного отчёта на экран терминала */
void report_print_stdout(const CaptureList *list, FilterMode mode) {
    if (list != NULL) {
        write_report_stream(stdout, list, mode);
    }
}

/* Сохранение отчёта в файл*/
int report_save_to_file(const CaptureList *list, FilterMode mode, const char *filename) {
    if (list == NULL || filename == NULL) {
        return -1;
    }

    FILE *fp = fopen(filename, "w");
    if (fp == NULL) {
        perror("report: fopen");
        return -1;
    }

    write_report_stream(fp, list, mode);
    fclose(fp);
    printf("Отчёт успешно сохранён в файл: %s\n", filename);
    return 0;
}