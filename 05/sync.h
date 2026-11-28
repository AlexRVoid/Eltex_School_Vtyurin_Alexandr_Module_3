#ifndef    SYNC_H
#define SYNC_H

#include <semaphore.h>

sem_t *ipc_sem_create(const char *name);
sem_t *ipc_sem_open(const char *name);
int ipc_sem_lock(sem_t *sem);
int ipc_sem_unlock(sem_t *sem);
void ipc_sem_close(sem_t *sem);
void ipc_sem_unlink(const char *name);

#endif /* SYNC_H */