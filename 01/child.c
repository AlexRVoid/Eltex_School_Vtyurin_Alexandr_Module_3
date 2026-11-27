#include "child.h"
#include "param.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>


static int read_from_pipe(int fd_data_in, int fd_ack_out, void *buf, size_t count, const char *ack) {
    ssize_t bytes_read = read(fd_data_in, buf, count);
    if (bytes_read <= 0) {
        perror("child: read from data pipe");
        return -1;
    }

    if (write(fd_ack_out, ack, 1) == -1) {
        perror("child: write ack to ack pipe");
        return -1;
    }

    return bytes_read;
}

static int receive_file_meta(int fd_data_in, int fd_ack_out, char *dst_path, size_t *expected_size) {
    if (read_from_pipe(fd_data_in, fd_ack_out, dst_path, PATH_MAX_LEN, "p") == -1) {
        return -1;
    }

    if (read_from_pipe(fd_data_in, fd_ack_out, expected_size, sizeof(size_t), "s") == -1) {
        return -1;
    }

    return 0;
}

int child_run (int fd_data_in, int fd_ack_out){
    char dst_path[PATH_MAX_LEN];
    size_t expected_size = 0;

    write(fd_ack_out, "r", 1); // Отправляем подтверждение родителю, что готовы принять метаданные
    
    if (receive_file_meta(fd_data_in, fd_ack_out, dst_path, &expected_size) == -1) {
        fprintf(stderr, "Ошибка при получении метаданных файла\n");
        return -1;
    }

    char copy_path[PATH_MAX_LEN+6]; // +6 для ".copy" и завершающего нуля
    snprintf(copy_path, sizeof(copy_path), "%s.copy", dst_path);

    int dst_fd = open(copy_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dst_fd == -1) {
        perror("child: open dst file");
        return -1;
    }

    uint8_t buf[CHUNK_SIZE];
    ssize_t bytes_read;
    ssize_t total_bytes_read = 0;

    while (total_bytes_read < expected_size){
        bytes_read = read_from_pipe(fd_data_in, fd_ack_out, buf, CHUNK_SIZE, "d");
        if (bytes_read == -1) { 
            perror("child: read data pipe");
            close(dst_fd);
            return -1;
        }
        if (write(dst_fd, buf, bytes_read) == -1) {
            perror("child: write to dst file");
            close(dst_fd);
            return -1;
        }
        total_bytes_read += bytes_read;
    }

    char ack;
    read(fd_data_in, &ack, 1); // Ожидаем подтверждение от родителя о завершении передачи данных
    if (ack != 'f') {
        fprintf(stderr, "child: не получено подтверждение о завершении передачи данных\n");
        close(dst_fd);
        return -1;
    }

    close(dst_fd);

    return 0;
}