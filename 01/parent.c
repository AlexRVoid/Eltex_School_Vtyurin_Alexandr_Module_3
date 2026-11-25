#include "parent.h"
#include "param.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>



static int write_in_pipe(int fd_data_out, int fd_ack_in, const void *buf, size_t count, const char *ack) {
    if (write(fd_data_out, buf, count) == -1) {
        perror("parent: write to data pipe");
        return -1;
    }

    char read_buf = 0;
    ssize_t ack_res = read(fd_ack_in, &read_buf, 1);
    if (ack_res <= 0 || read_buf != *ack) {
        fprintf(stderr, "parent: не получено подтверждение от потомка\n");
        return -1;
    }

    return 0;
}

static int send_file_data(const char *src_path, size_t file_size, int fd_data_out, int fd_ack_in) {
    if (write_in_pipe(fd_data_out, fd_ack_in, src_path, strlen(src_path) + 1, "p") == -1) {
        return -1;
    }
    if (write_in_pipe(fd_data_out, fd_ack_in, &file_size, sizeof(size_t), "s") == -1) {
        return -1;
    }

    return 0;

}

int parent_run(const char *src_path, int fd_data_out, int fd_ack_in) {
    int src_fd = open(src_path, O_RDONLY);
    if (src_fd == -1) {
        perror("parent: open src file");
        return -1;
    }

    uint8_t buf[CHUNK_SIZE];
    ssize_t bytes_read;

    struct stat st;
    if (fstat(src_fd, &st) < 0) {
        perror("fstat");
        close(src_fd);
        return -1;
    }

    char read_buf = 0;
    if (read(fd_ack_in, &read_buf, 1) != 1 || read_buf != 'r') {
        fprintf(stderr, "parent: не получено подтверждение от потомка\n");
        close(src_fd);
        return -1;
    }

    if (send_file_data(src_path, (size_t)st.st_size, fd_data_out, fd_ack_in)) {
        close(src_fd);
        fprintf(stderr, "parent: не удалось отправить данные файла\n");
        return -1;
    }

    while ((bytes_read = read(src_fd, buf, sizeof(buf))) > 0) {
        /* 1. Отправляем порцию данных потомку */
        if (write_in_pipe(fd_data_out, fd_ack_in, buf, (size_t)bytes_read, "d") == -1) {
            close(src_fd);
            fprintf(stderr, "parent: не удалось отправить данные\n");
            return -1;
        }
    }

    if (bytes_read == -1) {
        perror("parent: read src file");
        close(src_fd);
        return -1;
    }

    if (write(fd_data_out, "f", 1) == -1) { // Отправляем сигнал окончания передачи данных
        perror("parent: write end signal");
        close(src_fd);
        return -1;
    }

    close(src_fd);

    return 0;
}