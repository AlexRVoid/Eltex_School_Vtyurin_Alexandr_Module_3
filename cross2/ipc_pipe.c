#define _DEFAULT_SOURCE

#include "ipc_pipe.h"

#include <stdint.h>
#include <errno.h>
#include <unistd.h>

/* гарантированно записывает все len байтов из буфера buf в канал fd. */
int ipc_write_full(int fd, const void *buf, size_t len) {
    const uint8_t *ptr = (const uint8_t *)buf; // побайтовый указатель на начало буфера данных
    size_t written = 0;

    while (written < len) {
        ssize_t n = write(fd, ptr + written, len - written);
        if (n <= 0) {
            if (n == -1 && errno == EINTR) {
                continue;
            }
            return -1;
        }
        written += (size_t)n;
    }
    return 0;
}

/* вычитывает ровно len байтов из канала fd */
int ipc_read_full(int fd, void *buf, size_t len) {
    uint8_t *ptr = (uint8_t *)buf;
    size_t total = 0;

    while (total < len) {
        ssize_t n = read(fd, ptr + total, len - total);
        if (n == 0) {
            return 0; /* Канал закрыт (EOF) */
        }
        if (n < 0) {
            if (errno == EINTR) {
                return -1;
            }
            return -1;
        }
        total += (size_t)n;
    }
    return 1;
}