#ifndef IPC_PIPE_H
#define IPC_PIPE_H

#include <stddef.h>

int ipc_write_full(int fd, const void *buf, size_t len);
int ipc_read_full(int fd, void *buf, size_t len);

#endif /* IPC_PIPE_H */