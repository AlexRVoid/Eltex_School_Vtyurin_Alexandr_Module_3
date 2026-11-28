#define _POSIX_C_SOURCE 200809L

#include "consumer.h"
#include "protocol.h"
#include "sync.h"

#include <stdio.h>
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
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("consumer: sigaction SIGINT");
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

int consumer_run(void) {
    if (setup_signals() == -1) {
        return -1;
    }

    /* 1. Подключаемся к именованному семафору */
    sem_t *sem = ipc_sem_open(SEM_NAME);
    if (sem == NULL) {
        return -1;
    }

    /* 2. Открываем существующий объект разделяемой памяти (O_RDWR нужен для обнуления count) */
    int shm_fd = shm_open(SHM_NAME, O_RDWR, 0666);
    if (shm_fd == -1) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: разделяемая память '%s' не найдена.\n", SHM_NAME);
        } else {
            perror("consumer: shm_open");
        }
        ipc_sem_close(sem);
        return -1;
    }

    /* Узнаём фактический размер сегмента через fstat */
    struct stat st;
    if (fstat(shm_fd, &st) == -1 || st.st_size < (off_t)sizeof(ShmHeader)) {
        perror("consumer: fstat");
        close(shm_fd);
        ipc_sem_close(sem);
        return -1;
    }

    size_t shm_size = (size_t)st.st_size;
    void *shm_raw = mmap(NULL, shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    close(shm_fd);

    if (shm_raw == MAP_FAILED) {
        perror("consumer: mmap");
        ipc_sem_close(sem);
        return -1;
    }

    uint8_t *shm_base = (uint8_t *)shm_raw;
    ShmHeader *header = (ShmHeader *)shm_raw;
    pid_t my_pid = getpid();

    printf("CONSUMER (PID %d): подключён к POSIX SHM '%s' (%zu байт).\n",
           (int)my_pid, SHM_NAME, shm_size);

    int local_data[MAX_ARRAY_LEN];

    while (!stop_requested) {
        if (ipc_sem_lock(sem) == -1) {
            if (errno != EINTR) {
                perror("consumer: sem_wait");
            }
            break;
        }

        int found = 0;
        size_t local_count = 0;
        size_t found_offset = 0;
        size_t curr_offset = header->head_offset;

        /* Ищем первый необработанный блок данных в односвязном списке */
        while (curr_offset != 0) {
            BlockHeader *curr = (BlockHeader *)(shm_base + curr_offset);
            if (curr->count > 0) {
                local_count = curr->count <= MAX_ARRAY_LEN ? curr->count : MAX_ARRAY_LEN;
                memcpy(local_data, curr->data, local_count * sizeof(int));

                /* Помечаем набор как обработанный (count = 0) внутри критической секции */
                curr->count = 0;
                found = 1;
                found_offset = curr_offset;
                break;
            }
            curr_offset = curr->next_offset;
        }

        int done = header->generation_done;

        /* Отпускаем семафор до вывода на экран и сна */
        if (ipc_sem_unlock(sem) == -1) {
            break;
        }

        if (found) {
            int min_val = local_data[0];
            int max_val = local_data[0];

            for (size_t i = 1; i < local_count; i++) {
                if (local_data[i] < min_val) {
                    min_val = local_data[i];
                }
                if (local_data[i] > max_val) {
                    max_val = local_data[i];
                }
            }

            printf("CONSUMER (PID %d): набор (offset=%zu, count=%zu) -> min = %d, max = %d\n",
                   (int)my_pid, found_offset, local_count, min_val, max_val);

            if (sleep_ms(CONSUMER_SLEEP_MS) == -1) {
                break;
            }
        } else {
            if (done) {
                printf("CONSUMER (PID %d): все наборы обработаны, завершение работы.\n", (int)my_pid);
                break;
            }
            if (sleep_ms(CONSUMER_POLL_MS) == -1) {
                break;
            }
        }
    }

    if (stop_requested) {
        printf("\nCONSUMER (PID %d): получен сигнал SIGINT.\n", (int)my_pid);
    }

    if (munmap(shm_raw, shm_size) == -1) {
        perror("consumer: munmap");
    }
    ipc_sem_close(sem);

    return 0;
}