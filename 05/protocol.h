#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>

/* Имена объектов POSIX IPC (обязаны начинаться с одного символа '/') */
#define SHM_NAME           "/shm_prodcons_mem"
#define SEM_NAME           "/shm_prodcons_sem"

/* Размер памяти по умолчанию (небольшой, чтобы память заполнялась за несколько секунд) */
#define DEFAULT_SHM_SIZE   2048U
#define MIN_SHM_SIZE       256U

/* Параметры генерируемых массивов */
#define MIN_ARRAY_LEN      3U
#define MAX_ARRAY_LEN      15U
#define RAND_MIN_VAL       -100
#define RAND_MAX_VAL       100

/* Задержки (в миллисекундах) */
#define PRODUCER_SLEEP_MS  300L
#define PRODUCER_WAIT_MS   500L
#define CONSUMER_SLEEP_MS  600L
#define CONSUMER_POLL_MS   200L

/* Заголовок сегмента разделяемой памяти (располагается по смещению 0) */
typedef struct ShmHeader{
    size_t capacity;        /* Общий размер сегмента в байтах */
    size_t used_offset;     /* Смещение до начала свободной области */
    size_t head_offset;     /* Смещение первого блока списка (0, если список пуст) */
    size_t tail_offset;     /* Смещение последнего блока списка */
    int generation_done;    /* 1, если производитель завершил работу или заполнил память */
} ShmHeader;

/* Заголовок отдельного блока данных (узел односвязного списка) */
typedef struct BlockHeader{
    size_t count;           /* Количество элементов в массиве (0 = набор уже обработан) */
    size_t next_offset;     /* Смещение следующего блока от начала SHM (0 = последний блок) */
    int data[];             /* Гибкий массив элементов (ISO C99) */
} BlockHeader;

/* Выравнивание смещения вверх до границы align (степень двойки) */
static inline size_t align_up(size_t value, size_t align) {
    return (value + (align - 1U)) & ~(align - 1U);
}

#endif /* PROTOCOL_H */