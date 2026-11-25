#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <limits.h>

#include "child.h"
#include "parent.h"
#include "param.h"



void print_help(const char *prog_name) {
    printf("Использование: %s [-h] [-v]\n", prog_name);
    printf("  -h    Показать справку\n");
    printf("  -p    Название канала \n");
    printf("  -f    Путь к копируемому файлу \n");
}



int main(int argc, char *argv[]) {
    int opt;
    char *filePath = NULL;
    char *pipeName = NULL;
    pid_t pid;


    // Разбираем флаги: 'v' (без аргумента), 'f:' (требует аргумент)
    while ((opt = getopt(argc, argv, "p:f:h")) != -1) {
        switch (opt) {
            case 'p':
                pipeName = optarg;
                break;
            case 'f':
                filePath = optarg; // optarg содержит значение после -f
                break;
            case 'h': 
                print_help(argv[0]);
                return 0;
            default: // срабатывает при неизвестном ключе или ошибке
                fprintf(stderr, "Использование: %s [-p] [-f путь]\n", argv[0]);
                return 1;
        }
    }

    if (filePath == NULL){
        fprintf(stderr, "Не указан путь к файлу");
        return 1;
    }


    /* Переменные для неименованных каналов */
    int data_pipe[2]; // [0] - чтение, [1] - запись 
    int ack_pipe[2];

    /* Буферы путей для именованных каналов */
    char data_fifo_path[PATH_MAX_LEN];
    char ack_fifo_path[PATH_MAX_LEN];

    //Подготовка каналов
    if (pipeName == NULL) {
        /* Режим неименованных каналов */
        if (pipe(data_pipe) == -1 || pipe(ack_pipe) == -1) {
            perror("pipe");
            return 1;
        }
    } else {
        /* Режим именованных каналов (FIFO): формируем 2 имени и создаём в ФС */
        snprintf(data_fifo_path, sizeof(data_fifo_path), "%s_data", pipeName);
        snprintf(ack_fifo_path,  sizeof(ack_fifo_path),  "%s_ack",  pipeName);

        /* На случай, если файлы остались от прошлого аварийного запуска */
        unlink(data_fifo_path);
        unlink(ack_fifo_path);

        if (mkfifo(data_fifo_path, 0666) == -1 || mkfifo(ack_fifo_path, 0666) == -1) {
            perror("mkfifo");
            return 1;
        }
    }

    
   

    switch(pid = fork()) {
        case -1:
            perror("fork");
            exit(EXIT_FAILURE);

        case 0: /* Потомок */
            printf("CHILD: PID - %d\n", getpid());
            printf("CHILD: PPID - %d\n", getppid());
            int fd_data_in = -1;
            int fd_ack_out = -1;

            if (pipeName == NULL) {
                close(data_pipe[1]);
                close(ack_pipe[0]);
                fd_data_in = data_pipe[0];
                fd_ack_out = ack_pipe[1];
            } else {
                fd_data_in = open(data_fifo_path, O_RDONLY);
                fd_ack_out = open(ack_fifo_path,  O_WRONLY);
                if (fd_data_in == -1 || fd_ack_out == -1) {
                    perror("child open fifo");
                    _exit(EXIT_FAILURE);
                }
            }

            if (child_run(fd_data_in, fd_ack_out) == -1) {
                _exit(EXIT_FAILURE);
            }

            close(fd_data_in);
            close(fd_ack_out);
            _exit(EXIT_SUCCESS);

        default: /* Родитель */
            printf("PARENT: PID - %d\n", getpid());
            printf("PARENT: CHILD PID - %d\n", pid);
            
            int fd_data_out = -1;
            int fd_ack_in   = -1;

            if (pipeName == NULL) {
                close(data_pipe[0]);
                close(ack_pipe[1]);
                fd_data_out = data_pipe[1];
                fd_ack_in   = ack_pipe[0];
            } else {
                fd_data_out = open(data_fifo_path, O_WRONLY);
                fd_ack_in   = open(ack_fifo_path,  O_RDONLY);
                if (fd_data_out == -1 || fd_ack_in == -1) {
                    perror("parent open fifo");
                    exit(EXIT_FAILURE);
                }
            }

            if (parent_run(filePath, fd_data_out, fd_ack_in) == -1) {
                exit(EXIT_FAILURE);
            }

            /* Закрытие fd_data_out посылает EOF потомку, чтобы тот завершил цикл read() */
            close(fd_data_out);
            close(fd_ack_in);

            int rv = 0;
            wait(&rv);
            printf("PARENT: RETURN STATUS FOR CHILD- %d\n", WEXITSTATUS(rv));

            if (pipeName != NULL) {
                unlink(data_fifo_path);
                unlink(ack_fifo_path);
            }

            exit(EXIT_SUCCESS);
    }


    return 0;
}
