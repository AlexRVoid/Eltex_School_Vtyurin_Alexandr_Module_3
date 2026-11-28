#define _XOPEN_SOURCE 700

#include "sync.h"

#include <stdio.h>
#include <errno.h>
#include <sys/ipc.h>
#include <sys/sem.h>

/* По стандарту POSIX программа должна объявлять union semun самостоятельно */
union semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
};

int sem_create(key_t key) {
    int semid = semget(key, 1, IPC_CREAT | IPC_EXCL | 0666); // Создаём семафор атомарно (IPC_CREAT | IPC_EXCL) с правами 0666
    if (semid == -1) {
        if (errno == EEXIST) {
            fprintf(stderr, "Ошибка: семафор уже существует (производитель уже запущен).\n");
        } else {
            perror("sem_create: semget");
        }
        return -1;
    }

    union semun arg;
    arg.val = 1; /* Инициализируем двоичный семафор в открытое состояние (1) */
    if (semctl(semid, 0, SETVAL, arg) == -1) {// Устанавливаем значение семафора в 1
        perror("sem_create: semctl SETVAL");
        semctl(semid, 0, IPC_RMID);
        return -1;
    }

    return semid;
}

int sem_open(key_t key) {// Подключаемся к уже созданному семафору без флага IPC_CREAT
    int semid = semget(key, 1, 0666);
    if (semid == -1) {
        if (errno == ENOENT) {
            fprintf(stderr, "Ошибка: семафор не найден. Сначала запустите производителя (-p).\n");
        } else {
            perror("sem_open: semget");
        }
        return -1;
    }
    return semid;
}

int sem_lock(int semid) {// Блокируем семафор для входа в критическую секцию
    struct sembuf op;
    op.sem_num = 0;        /* Номер семафора в массиве */
    op.sem_op  = -1;       /* Уменьшаем семафор на 1 (вход в критическую секцию) */
    op.sem_flg = SEM_UNDO; /* Откат операции ядром при аварийном падении процесса */

    if (semop(semid, &op, 1) == -1) {
        return -1;
    }
    return 0;
}

int sem_unlock(int semid) { // Разблокируем семафор для выхода из критической секции
    struct sembuf op;
    op.sem_num = 0;
    op.sem_op  = 1;        /* Увеличиваем семафор на 1 (выход из критической секции) */
    op.sem_flg = SEM_UNDO; /* Откат операции ядром при аварийном падении процесса */

    if (semop(semid, &op, 1) == -1) {
        return -1;
    }
    return 0;
}

void sem_destroy(int semid) { // Удаляем семафор, если он существует
    if (semid != -1) {
        if (semctl(semid, 0, IPC_RMID) == -1 && errno != EINVAL && errno != EIDRM) {
            perror("sem_destroy: semctl IPC_RMID");
        }
    }
}