#define _POSIX_C_SOURCE 200809L

#include "sync.h"

#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

sem_t *ipc_sem_create(const char *name) {
    /* Создаём семафор атомарно (O_CREAT | O_EXCL) с начальным значением 1 */
    sem_t *sem = sem_open(name, O_CREAT | O_EXCL, 0666, 1U);
    if (sem == SEM_FAILED) {
        if (errno == EEXIST) {
            fprintf(stderr, "Ошибка: семафор '%s' уже существует (производитель уже запущен).\n", name);
        } else {
            perror("ipc_sem_create: sem_open");
        }
        return NULL;
    }
    return sem;
}

sem_t *ipc_sem_open(const char *name) {
    /* Подключаемся к уже созданному семафору без флага O_CREAT */
    sem_t *sem = sem_open(name, 0);
    if (sem == SEM_FAILED) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: семафор '%s' не найден. Сначала запустите производителя (-p).\n", name);
        } else {
            perror("ipc_sem_open: sem_open");
        }
        return NULL;
    }
    return sem;
}

int ipc_sem_lock(sem_t *sem) {
    if (sem_wait(sem) == -1) {
        return -1;
    }
    return 0;
}

int ipc_sem_unlock(sem_t *sem) {
    if (sem_post(sem) == -1) {
        return -1;
    }
    return 0;
}

void ipc_sem_close(sem_t *sem) {
    if (sem != NULL && sem != SEM_FAILED) {
        if (sem_close(sem) == -1) {
            perror("ipc_sem_close: sem_close");
        }
    }
}

void ipc_sem_unlink(const char *name) {
    if (sem_unlink(name) == -1 && errno != ENOENT) {
        perror("ipc_sem_unlink: sem_unlink");
    }
}