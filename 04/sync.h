#ifndef SYNC_H
#define SYNC_H

#include <sys/types.h>

int sem_create(key_t key);
int sem_open(key_t key);
int sem_lock(int semid);
int sem_unlock(int semid);
void sem_destroy(int semid);

#endif /* SYNC_H */