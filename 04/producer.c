#define _XOPEN_SOURCE 700

#include "producer.h"
#include "protocol.h"
#include "sync.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <sys/ipc.h>
#include <sys/shm.h>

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
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("producer: sigaction SIGINT");
        return -1;
    }
    return 0;
}

static int sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec  = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;

    if (nanosleep(&ts, NULL) == -1 && errno == EINTR) {
        return -1;
    }
    return 0;
}

static int rand_range(int min_val, int max_val) {
    return min_val + rand() % (max_val - min_val + 1);
}

int producer_run(size_t shm_size) {
    if (shm_size < MIN_SHM_SIZE) {
        fprintf(stderr, "Ошибка: размер памяти должен быть не менее %u байт.\n", MIN_SHM_SIZE);
        return -1;
    }

    if (setup_signals() == -1) {
        return -1;
    }

    key_t key = ftok(FTOK_PATH, FTOK_PROJ_ID);
    if (key == -1) {
        perror("producer: ftok");
        return -1;
    }

    int semid = sem_create(key);//Создаём семафор для синхронизации доступа к разделяемой памяти
    if (semid == -1) {
        return -1;
    }

    int shmid = shmget(key, shm_size, IPC_CREAT | IPC_EXCL | 0666); // Создаём сегмент разделяемой памяти
    if (shmid == -1) {
        if (errno == EEXIST) {
            fprintf(stderr, "Ошибка: сегмент разделяемой памяти уже существует.\n");
        } else {
            perror("producer: shmget");
        }
        sem_destroy(semid);
        return -1;
    }

    void *shm_raw = shmat(shmid, NULL, 0); // Подключаем сегмент разделяемой памяти к адресному пространству процесса
    if (shm_raw == (void *)-1) {
        perror("producer: shmat");
        shmctl(shmid, IPC_RMID, NULL);
        sem_destroy(semid);
        return -1;
    }

    uint8_t *shm_base = (uint8_t *)shm_raw; // Базовый адрес сегмента разделяемой памяти
    ShmHeader *header = (ShmHeader *)shm_raw;// Заголовок сегмента разделяемой памяти

    /* Инициализируем заголовок сегмента под защитой семафора */
    if (sem_lock(semid) == -1) { // Блокируем семафор для безопасного доступа к разделяемой памяти
        shmdt(shm_raw);
        shmctl(shmid, IPC_RMID, NULL);
        sem_destroy(semid);
        return -1;
    }

    header->capacity        = shm_size;
    header->used_offset     = align_up(sizeof(ShmHeader), 8U);
    header->head_offset     = 0;
    header->tail_offset     = 0;
    header->generation_done = 0;

    sem_unlock(semid); // Разблокируем семафор после инициализации заголовка сегмента разделяемой памяти

    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());// Инициализируем генератор случайных чисел с использованием текущего времени и PID процесса
    printf("PRODUCER (PID %d): запущен. Размер SHM: %zu байт (shmid=%d, semid=%d).\n",
           (int)getpid(), shm_size, shmid, semid);

    size_t min_block_bytes = align_up(sizeof(BlockHeader) + MIN_ARRAY_LEN * sizeof(int), 8U); // Минимальный размер блока данных с учётом выравнивания
    size_t block_num = 0;

    /* 1. ФАЗА ГЕНЕРАЦИИ НАБОРОВ ЧИСЕЛ ДО ИСЧЕРПАНИЯ ПАМЯТИ */
    while (!stop_requested) {
        size_t count = (size_t)rand_range((int)MIN_ARRAY_LEN, (int)MAX_ARRAY_LEN); // Генерируем случайное количество элементов в массиве
        size_t block_bytes = align_up(sizeof(BlockHeader) + count * sizeof(int), 8U); // Вычисляем размер блока данных с учётом выравнивания

        if (sem_lock(semid) == -1) {// Блокируем семафор для безопасного доступа к разделяемой памяти
            break;
        }

        /* Проверяем, поместится ли хотя бы минимальный блок */
        if (header->used_offset + min_block_bytes > header->capacity) {
            header->generation_done = 1;
            sem_unlock(semid);
            printf("PRODUCER: память исчерпана (%zu / %zu байт). Генерация завершена.\n",
                   header->used_offset, header->capacity);
            break;
        }

        /* Если случайный блок не влезает целиком, подгоняем его размер под остаток памяти */
        if (header->used_offset + block_bytes > header->capacity) {
            size_t free_bytes = header->capacity - header->used_offset;
            count = (free_bytes - sizeof(BlockHeader)) / sizeof(int);
            block_bytes = align_up(sizeof(BlockHeader) + count * sizeof(int), 8U);
        }

        size_t new_offset = header->used_offset;
        BlockHeader *block = (BlockHeader *)(shm_base + new_offset); // Создаём новый блок данных в сегменте разделяемой памяти по смещению new_offset
        block->count       = count;
        block->next_offset = 0; /* Новый блок становится последним в списке */

        block_num++;
        printf("PRODUCER: блок #%zu (offset=%zu, count=%zu): [", block_num, new_offset, count);
        for (size_t i = 0; i < count; i++) {// Генерируем случайные числа и заполняем массив данных в блоке
            block->data[i] = rand_range(RAND_MIN_VAL, RAND_MAX_VAL);
            printf("%d%s", block->data[i], (i + 1 < count) ? ", " : "");
        }
        printf("]\n");

        /* Связываем новый блок с хвостом односвязного списка */
        if (header->head_offset == 0) {
            header->head_offset = new_offset;
        } else {
            BlockHeader *tail = (BlockHeader *)(shm_base + header->tail_offset);
            tail->next_offset = new_offset;
        }

        header->tail_offset  = new_offset;
        header->used_offset += block_bytes;

        sem_unlock(semid);

        if (sleep_ms(PRODUCER_SLEEP_MS) == -1) {
            break;
        }
    }

    /* 2. ФАЗА ОЖИДАНИЯ ОБРАБОТКИ ВСЕХ НАБОРОВ ПОТРЕБИТЕЛЯМИ */
    while (!stop_requested) {
        if (sem_lock(semid) == -1) {
            break;
        }

        int all_processed = 1;
        size_t remaining = 0;
        size_t curr_offset = header->head_offset;

        while (curr_offset != 0) {
            BlockHeader *curr = (BlockHeader *)(shm_base + curr_offset);
            if (curr->count > 0) {
                all_processed = 0;
                remaining++;
            }
            curr_offset = curr->next_offset;
        }

        sem_unlock(semid);

        if (all_processed) {
            printf("PRODUCER: все наборы обработаны потребителями. Завершение работы.\n");
            break;
        }

        printf("PRODUCER: ожидание обработки (осталось наборов: %zu)...\n", remaining);
        if (sleep_ms(PRODUCER_WAIT_MS) == -1) {
            break;
        }
    }

    if (stop_requested) {
        printf("\nPRODUCER: получен сигнал SIGINT, принудительное завершение...\n");
    }

    /* 3. ОТКЛЮЧЕНИЕ И УДАЛЕНИЕ РЕСУРСОВ ЯДРА */
    if (shmdt(shm_raw) == -1) { // Отключаем сегмент разделяемой памяти от адресного пространства процесса
        perror("producer: shmdt");
    }
    if (shmctl(shmid, IPC_RMID, NULL) == -1) {// Удаляем сегмент разделяемой памяти из ядра
        perror("producer: shmctl IPC_RMID");
    }
    sem_destroy(semid); // Удаляем семафор из ядра

    printf("PRODUCER: разделяемая память и семафор удалены.\n");
    return 0;
}