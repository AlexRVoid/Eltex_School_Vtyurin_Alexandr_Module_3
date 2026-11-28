#define _XOPEN_SOURCE 700

#include "consumer.h"
#include "protocol.h"
#include "sync.h"

#include <stdio.h>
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

    key_t key = ftok(FTOK_PATH, FTOK_PROJ_ID); // Генерируем ключ для доступа к семафору и разделяемой памяти
    if (key == -1) {
        perror("consumer: ftok");
        return -1;
    }

    int semid = sem_open(key); // Открываем существующий семафор для синхронизации доступа к разделяемой памяти
    if (semid == -1) {
        return -1;
    }

    /* Подключаемся к существующему сегменту (size = 0, без IPC_CREAT) */
    int shmid = shmget(key, 0, 0666);
    if (shmid == -1) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: разделяемая память не найдена.\n");
        } else {
            perror("consumer: shmget");
        }
        return -1;
    }

    void *shm_raw = shmat(shmid, NULL, 0);// Подключаем сегмент разделяемой памяти к адресному пространству процесса
    if (shm_raw == (void *)-1) {
        perror("consumer: shmat");
        return -1;
    }

    uint8_t *shm_base = (uint8_t *)shm_raw;// Базовый адрес сегмента разделяемой памяти
    ShmHeader *header = (ShmHeader *)shm_raw;// Заголовок сегмента разделяемой памяти
    pid_t my_pid = getpid();

    printf("CONSUMER (PID %d): подключён к SHM (shmid=%d, semid=%d).\n",
           (int)my_pid, shmid, semid);

    int local_data[MAX_ARRAY_LEN];

    while (!stop_requested) {
        if (sem_lock(semid) == -1) {// Блокируем семафор для безопасного доступа к разделяемой памяти
            if (errno == EIDRM || errno == EINVAL) {
                printf("CONSUMER (PID %d): семафор удалён производителем.\n", (int)my_pid);
            } else if (errno != EINTR) {
                perror("consumer: sem_lock");
            }
            break;
        }

        int found = 0;
        size_t local_count = 0;
        size_t found_offset = 0;
        size_t curr_offset = header->head_offset;

        /* Проходим по односвязному списку в поисках первого необработанного набора */
        while (curr_offset != 0) {
            BlockHeader *curr = (BlockHeader *)(shm_base + curr_offset);
            if (curr->count > 0) {
                local_count = curr->count <= MAX_ARRAY_LEN ? curr->count : MAX_ARRAY_LEN; // Ограничиваем количество элементов до MAX_ARRAY_LEN для локального буфера
                memcpy(local_data, curr->data, local_count * sizeof(int)); // Копируем данные в локальный буфер, чтобы минимизировать время удержания семафора

                /* Помечаем набор как обработанный (count = 0) внутри критической секции */
                curr->count = 0;
                found = 1;
                found_offset = curr_offset;
                break;
            }
            curr_offset = curr->next_offset;
        }

        int done = header->generation_done; // Проверяем, завершил ли производитель генерацию всех наборов

        /* Сразу освобождаем семафор, чтобы другие потребители не ждали нашего вывода и сна */
        if (sem_unlock(semid) == -1) {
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

    if (shmdt(shm_raw) == -1) {
        perror("consumer: shmdt");
    }

    return 0;
}