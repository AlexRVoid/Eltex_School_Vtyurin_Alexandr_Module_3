#define _POSIX_C_SOURCE 200809L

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
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>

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
    sa.sa_flags = 0; /* Без SA_RESTART, чтобы nanosleep и sem_wait прерывались по EINTR */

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

    /* 1. Создаём объект разделяемой памяти POSIX */
    int shm_fd = shm_open(SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0666);
    if (shm_fd == -1) {
        if (errno == EEXIST) {
            fprintf(stderr, "Ошибка: разделяемая память '%s' уже существует.\n", SHM_NAME);
        } else {
            perror("producer: shm_open");
        }
        return -1;
    }

    /* Задаём размер нового объекта памяти (после shm_open размер равен 0) */
    if (ftruncate(shm_fd, (off_t)shm_size) == -1) {
        perror("producer: ftruncate");
        close(shm_fd);
        shm_unlink(SHM_NAME);
        return -1;
    }

    /* Отображаем объект в виртуальное адресное пространство процесса */
    void *shm_raw = mmap(NULL, shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    close(shm_fd); /* После mmap файловый дескриптор больше не нужен */

    if (shm_raw == MAP_FAILED) {
        perror("producer: mmap");
        shm_unlink(SHM_NAME);
        return -1;
    }

    uint8_t *shm_base = (uint8_t *)shm_raw; // Базовый адрес сегмента разделяемой памяти
    ShmHeader *header = (ShmHeader *)shm_raw; // Заголовок сегмента разделяемой памяти

    /* Инициализируем заголовок до открытия семафора для потребителей */
    header->capacity        = shm_size;
    header->used_offset     = align_up(sizeof(ShmHeader), 8U);
    header->head_offset     = 0;
    header->tail_offset     = 0;
    header->generation_done = 0;

    /* 2. Создаём именованный семафор POSIX со значением 1 */
    sem_t *sem = ipc_sem_create(SEM_NAME);
    if (sem == NULL) {
        munmap(shm_raw, shm_size);
        shm_unlink(SHM_NAME);
        return -1;
    }

    srand((unsigned int)time(NULL) ^ (unsigned int)getpid()); // Инициализируем генератор случайных чисел уникальным значением для каждого процесса
    printf("PRODUCER (PID %d): запущен. Размер POSIX SHM '%s': %zu байт.\n",
           (int)getpid(), SHM_NAME, shm_size);

    size_t min_block_bytes = align_up(sizeof(BlockHeader) + MIN_ARRAY_LEN * sizeof(int), 8U); // Минимальный размер блока с учётом выравнивания
    size_t block_num = 0;

    /* 3. ФАЗА ГЕНЕРАЦИИ НАБОРОВ ЧИСЕЛ ДО ИСЧЕРПАНИЯ ПАМЯТИ */
    while (!stop_requested) {
        size_t count = (size_t)rand_range((int)MIN_ARRAY_LEN, (int)MAX_ARRAY_LEN);
        size_t block_bytes = align_up(sizeof(BlockHeader) + count * sizeof(int), 8U);

        if (ipc_sem_lock(sem) == -1) { // Блокируем семафор для безопасного доступа к разделяемой памяти
            break;
        }

        if (header->used_offset + min_block_bytes > header->capacity) { // Проверяем, достаточно ли памяти для минимального блока
            header->generation_done = 1;
            ipc_sem_unlock(sem);
            printf("PRODUCER: память исчерпана (%zu / %zu байт). Генерация завершена.\n",
                   header->used_offset, header->capacity);
            break;
        }

        if (header->used_offset + block_bytes > header->capacity) { // Если текущий блок не помещается, уменьшаем количество элементов до максимально возможного
            size_t free_bytes = header->capacity - header->used_offset;
            count = (free_bytes - sizeof(BlockHeader)) / sizeof(int);
            block_bytes = align_up(sizeof(BlockHeader) + count * sizeof(int), 8U);
        }

        size_t new_offset = header->used_offset; // Смещение нового блока от начала SHM
        BlockHeader *block = (BlockHeader *)(shm_base + new_offset); // Указатель на новый блок в сегменте разделяемой памяти
        block->count       = count;
        block->next_offset = 0;

        block_num++;
        printf("PRODUCER: блок #%zu (offset=%zu, count=%zu): [", block_num, new_offset, count);
        for (size_t i = 0; i < count; i++) { // Генерируем случайные числа в диапазоне [RAND_MIN_VAL, RAND_MAX_VAL] и заполняем блок
            block->data[i] = rand_range(RAND_MIN_VAL, RAND_MAX_VAL);
            printf("%d%s", block->data[i], (i + 1 < count) ? ", " : "");
        }
        printf("]\n");

        if (header->head_offset == 0) { // Если это первый блок, устанавливаем head_offset
            header->head_offset = new_offset;
        } else { // Если это не первый блок, обновляем next_offset последнего блока
            BlockHeader *tail = (BlockHeader *)(shm_base + header->tail_offset);
            tail->next_offset = new_offset;
        }

        header->tail_offset  = new_offset;
        header->used_offset += block_bytes;

        ipc_sem_unlock(sem); // Освобождаем семафор, чтобы потребители могли обрабатывать наборы

        if (sleep_ms(PRODUCER_SLEEP_MS) == -1) {
            break;
        }
    }

    /* 4. ФАЗА ОЖИДАНИЯ ОБРАБОТКИ ВСЕХ НАБОРОВ ПОТРЕБИТЕЛЯМИ */
    while (!stop_requested) {
        if (ipc_sem_lock(sem) == -1) {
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

        ipc_sem_unlock(sem);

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
        printf("\nPRODUCER: получен сигнал SIGINT, уведомление потребителей и выход...\n");
        /* Выставляем флаг завершения под защитой семафора, чтобы потребители корректно вышли */
        if (sem_wait(sem) == 0) {
            header->generation_done = 1;
            sem_post(sem);
        }
    }

    /* 5. ОТКЛЮЧЕНИЕ И УДАЛЕНИЕ ОБЪЕКТОВ POSIX IPC */
    if (munmap(shm_raw, shm_size) == -1) { // Отключаем сегмент разделяемой памяти от адресного пространства процесса
        perror("producer: munmap");
    }
    if (shm_unlink(SHM_NAME) == -1 && errno != ENOENT) { // Удаляем объект разделяемой памяти POSIX (игнорируем ENOENT, если объект уже удалён)
        perror("producer: shm_unlink");
    }

    ipc_sem_close(sem); // Закрываем дескриптор семафора POSIX (не удаляет сам семафор)
    ipc_sem_unlink(SEM_NAME); // Удаляем именованный семафор POSIX (игнорируем ENOENT, если объект уже удалён)

    printf("PRODUCER: разделяемая память и семафор POSIX удалены.\n");
    return 0;
}