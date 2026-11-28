#define _DEFAULT_SOURCE

#include "dispatcher.h"
#include "protocol.h"
#include "ipc_pipe.h"
#include "driver.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>

typedef struct DriverSlot{
    int   active;
    pid_t pid;
    int   cmd_fd;  /* Дескриптор записи команд водителю */
    int   resp_fd; /* Дескриптор чтения ответов от водителя */
} DriverSlot;

static volatile sig_atomic_t stop_cli = 0;

static void handle_cli_sigint(int sig) {
    (void)sig;
    stop_cli = 1;
}

static int setup_cli_signals(void) {
    struct sigaction sa_ign;
    memset(&sa_ign, 0, sizeof(sa_ign));
    sa_ign.sa_handler = SIG_IGN;
    sigemptyset(&sa_ign.sa_mask);
    if (sigaction(SIGPIPE, &sa_ign, NULL) == -1) {
        perror("dispatcher: sigaction SIGPIPE");
        return -1;
    }

    struct sigaction sa_int;
    memset(&sa_int, 0, sizeof(sa_int));
    sa_int.sa_handler = handle_cli_sigint;
    sigemptyset(&sa_int.sa_mask);
    sa_int.sa_flags = 0; /* Без SA_RESTART: select() прерывается по Ctrl+C */
    if (sigaction(SIGINT, &sa_int, NULL) == -1) {
        perror("dispatcher: sigaction SIGINT");
        return -1;
    }
    return 0;
}

static DriverSlot *find_driver_by_pid(DriverSlot *drivers, pid_t pid) {
    for (int i = 0; i < MAX_DRIVERS; i++) {
        if (drivers[i].active && drivers[i].pid == pid) {
            return &drivers[i];
        }
    }
    return NULL;
}

static DriverSlot *alloc_driver_slot(DriverSlot *drivers) {
    for (int i = 0; i < MAX_DRIVERS; i++) {
        if (!drivers[i].active) {
            return &drivers[i];
        }
    }
    return NULL;
}

/* Закрывает слот водителя и подбирает его статус завершения (без зомби) */
static void remove_driver_slot(DriverSlot *slot) {
    if (slot == NULL || !slot->active) {
        return;
    }
    if (slot->cmd_fd != -1) {
        close(slot->cmd_fd);
    }
    if (slot->resp_fd != -1) {
        close(slot->resp_fd);
    }
    waitpid(slot->pid, NULL, WNOHANG);
    memset(slot, 0, sizeof(*slot));
    slot->cmd_fd  = -1;
    slot->resp_fd = -1;
}

/* Синхронный запрос к конкретному водителю с ожиданием ответа через select() */
static int query_driver(DriverSlot *drv, const DriverCmd *cmd, DriverResp *out_resp) {
    if (ipc_write_full(drv->cmd_fd, cmd, sizeof(*cmd)) == -1) {
        return -1;
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(drv->resp_fd, &rfds);

    struct timeval tv;
    tv.tv_sec  = DRIVER_TIMEOUT_SEC;
    tv.tv_usec = 0;

    int sel = select(drv->resp_fd + 1, &rfds, NULL, NULL, &tv);
    if (sel <= 0) {
        return -1; /* Тайм-аут или прерывание сигналом */
    }

    int rd = ipc_read_full(drv->resp_fd, out_resp, sizeof(*out_resp));
    return (rd == 1) ? 0 : -1;
}

/* Команда create_driver: создание нового процесса через fork() */
static void cmd_create_driver(DriverSlot *drivers) {
    DriverSlot *slot = alloc_driver_slot(drivers);
    if (slot == NULL) {
        fprintf(stderr, "Ошибка: достигнут лимит водителей (%d).\n", MAX_DRIVERS);
        return;
    }

    int cmd_pipe[2];
    int resp_pipe[2];

    if (pipe(cmd_pipe) == -1) {
        perror("create_driver: pipe cmd");
        return;
    }
    if (pipe(resp_pipe) == -1) {
        perror("create_driver: pipe resp");
        close(cmd_pipe[0]);
        close(cmd_pipe[1]);
        return;
    }

    if (cmd_pipe[1] >= FD_SETSIZE || resp_pipe[0] >= FD_SETSIZE) {
        fprintf(stderr, "Ошибка: превышен лимит дескрипторов FD_SETSIZE.\n");
        close(cmd_pipe[0]);
        close(cmd_pipe[1]);
        close(resp_pipe[0]);
        close(resp_pipe[1]);
        return;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("create_driver: fork");
        close(cmd_pipe[0]);
        close(cmd_pipe[1]);
        close(resp_pipe[0]);
        close(resp_pipe[1]);
        return;
    }

    if (pid == 0) {
        /* --- ВЕТКА ДОЧЕРНЕГО ПРОЦЕССА (DRIVER) --- */
        close(cmd_pipe[1]);  /* Потомок не пишет в свой командный канал */
        close(resp_pipe[0]); /* Потомок не читает из своего ответного канала */

        /* Закрываем унаследованные от родителя каналы всех ранее созданных водителей */
        for (int i = 0; i < MAX_DRIVERS; i++) {
            if (drivers[i].active) {
                if (drivers[i].cmd_fd != -1) {
                    close(drivers[i].cmd_fd);
                }
                if (drivers[i].resp_fd != -1) {
                    close(drivers[i].resp_fd);
                }
            }
        }

        int exit_code = driver_process_main(cmd_pipe[0], resp_pipe[1]);
        _exit(exit_code);
    }

    /* --- ВЕТКА РОДИТЕЛЬСКОГО ПРОЦЕССА (ОПОРНЫЙ ПУНКТ / CLI) --- */
    close(cmd_pipe[0]);  /* Родитель не читает из командного канала */
    close(resp_pipe[1]); /* Родитель не пишет в ответный канал */

    slot->active  = 1;
    slot->pid     = pid;
    slot->cmd_fd  = cmd_pipe[1];
    slot->resp_fd = resp_pipe[0];

    printf("Driver created: PID %d\n", (int)pid);
}

/* Команда send_task <pid> <task_timer> */
static void cmd_send_task(DriverSlot *drivers, pid_t pid, uint32_t task_timer) {
    DriverSlot *drv = find_driver_by_pid(drivers, pid);
    if (drv == NULL) {
        printf("Error: driver with PID %d not found\n", (int)pid);
        return;
    }

    DriverCmd cmd;
    cmd.type         = CMD_SEND_TASK;
    cmd.task_seconds = task_timer;

    DriverResp resp;
    if (query_driver(drv, &cmd, &resp) == -1) {
        printf("Error: driver %d disconnected\n", (int)pid);
        remove_driver_slot(drv);
        return;
    }

    if (resp.code == RESP_BUSY) {
        printf("Busy %u\n", resp.rem_seconds);
    } else if (resp.code == RESP_OK) {
        printf("Task assigned to driver %d for %u sec\n", (int)pid, task_timer);
    }
}

/* Команда get_status <pid> */
static void cmd_get_status(DriverSlot *drivers, pid_t pid) {
    DriverSlot *drv = find_driver_by_pid(drivers, pid);
    if (drv == NULL) {
        printf("Error: driver with PID %d not found\n", (int)pid);
        return;
    }

    DriverCmd cmd;
    cmd.type         = CMD_GET_STATUS;
    cmd.task_seconds = 0;

    DriverResp resp;
    if (query_driver(drv, &cmd, &resp) == -1) {
        printf("Error: driver %d disconnected\n", (int)pid);
        remove_driver_slot(drv);
        return;
    }

    if (resp.code == RESP_BUSY) {
        printf("Busy %u\n", resp.rem_seconds);
    } else {
        printf("Available\n");
    }
}

/* Команда get_drivers */
static void cmd_get_drivers(DriverSlot *drivers) {
    int count = 0;

    for (int i = 0; i < MAX_DRIVERS; i++) {
        if (!drivers[i].active) {
            continue;
        }
        count++;

        DriverCmd cmd;
        cmd.type         = CMD_GET_STATUS;
        cmd.task_seconds = 0;

        DriverResp resp;
        if (query_driver(&drivers[i], &cmd, &resp) == -1) {
            printf("PID %d: Disconnected\n", (int)drivers[i].pid);
            remove_driver_slot(&drivers[i]);
            continue;
        }

        if (resp.code == RESP_BUSY) {
            printf("PID %d: Busy %u\n", (int)drivers[i].pid, resp.rem_seconds);
        } else {
            printf("PID %d: Available\n", (int)drivers[i].pid);
        }
    }

    if (count == 0) {
        printf("No active drivers.\n");
    }
}

static void print_cli_help(void) {
    printf("Доступные команды CLI:\n");
    printf("  create_driver                 - создать новый процесс водителя\n");
    printf("  send_task <pid> <task_timer>  - назначить задачу водителю на <task_timer> сек.\n");
    printf("  get_status <pid>              - проверить статус водителя (Available / Busy <sec>)\n");
    printf("  get_drivers                   - показать PID и статусы всех водителей\n");
    printf("  help                          - показать список команд\n");
    printf("  exit                          - завершить все процессы и выйти\n");
}

static void parse_and_execute(DriverSlot *drivers, char *line, int *should_exit) {
    /* Убираем завершающие переводы строки */
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }

    char *cmd_tok = strtok(line, " \t");
    if (cmd_tok == NULL) {
        return; /* Пустая строка */
    }

    if (strcmp(cmd_tok, "create_driver") == 0) {
        if (strtok(NULL, " \t") != NULL) {
            printf("Использование: create_driver\n");
            return;
        }
        cmd_create_driver(drivers);
    } else if (strcmp(cmd_tok, "send_task") == 0) {
        char *pid_tok  = strtok(NULL, " \t");
        char *time_tok = strtok(NULL, " \t");
        if (pid_tok == NULL || time_tok == NULL || strtok(NULL, " \t") != NULL) {
            printf("Использование: send_task <pid> <task_timer>\n");
            return;
        }

        char *end1 = NULL;
        char *end2 = NULL;
        long pid_val  = strtol(pid_tok, &end1, 10);
        unsigned long sec_val = strtoul(time_tok, &end2, 10);

        if (*end1 != '\0' || pid_val <= 0 || *end2 != '\0' || sec_val == 0 || sec_val > 86400UL) {
            printf("Ошибка: некорректные аргументы (pid > 0, 1 <= task_timer <= 86400).\n");
            return;
        }
        cmd_send_task(drivers, (pid_t)pid_val, (uint32_t)sec_val);
    } else if (strcmp(cmd_tok, "get_status") == 0) {
        char *pid_tok = strtok(NULL, " \t");
        if (pid_tok == NULL || strtok(NULL, " \t") != NULL) {
            printf("Использование: get_status <pid>\n");
            return;
        }

        char *end1 = NULL;
        long pid_val = strtol(pid_tok, &end1, 10);
        if (*end1 != '\0' || pid_val <= 0) {
            printf("Ошибка: некорректный PID.\n");
            return;
        }
        cmd_get_status(drivers, (pid_t)pid_val);
    } else if (strcmp(cmd_tok, "get_drivers") == 0) {
        if (strtok(NULL, " \t") != NULL) {
            printf("Использование: get_drivers\n");
            return;
        }
        cmd_get_drivers(drivers);
    } else if (strcmp(cmd_tok, "help") == 0) {
        print_cli_help();
    } else if (strcmp(cmd_tok, "exit") == 0 || strcmp(cmd_tok, "quit") == 0) {
        *should_exit = 1;
    } else {
        printf("Неизвестная команда '%s'. Введите 'help' для справки.\n", cmd_tok);
    }
}

static void shutdown_all_drivers(DriverSlot *drivers) {
    DriverCmd shutdown_cmd;
    shutdown_cmd.type         = CMD_SHUTDOWN;
    shutdown_cmd.task_seconds = 0;

    for (int i = 0; i < MAX_DRIVERS; i++) {
        if (drivers[i].active) {
            ipc_write_full(drivers[i].cmd_fd, &shutdown_cmd, sizeof(shutdown_cmd));
            close(drivers[i].cmd_fd);
            close(drivers[i].resp_fd);
            waitpid(drivers[i].pid, NULL, 0);
            drivers[i].active = 0;
        }
    }
}

int dispatcher_run(void) {
    if (setup_cli_signals() == -1) {
        return -1;
    }

    DriverSlot drivers[MAX_DRIVERS];
    memset(drivers, 0, sizeof(drivers));
    for (int i = 0; i < MAX_DRIVERS; i++) {
        drivers[i].cmd_fd  = -1;
        drivers[i].resp_fd = -1;
    }

    printf("=== Опорный пункт управления такси (CLI, мультиплексирование: select) ===\n");
    print_cli_help();
    printf("\ntaxi> ");
    fflush(stdout);

    char input_buf[MAX_LINE_LEN];
    int should_exit = 0;

    while (!stop_cli && !should_exit) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(STDIN_FILENO, &read_fds);
        int max_fd = STDIN_FILENO;

        /* Регистрируем в select() все каналы ответов активных водителей для отслеживания разрывов */
        for (int i = 0; i < MAX_DRIVERS; i++) {
            if (drivers[i].active && drivers[i].resp_fd != -1) {
                FD_SET(drivers[i].resp_fd, &read_fds);
                if (drivers[i].resp_fd > max_fd) {
                    max_fd = drivers[i].resp_fd;
                }
            }
        }

        int sel = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (sel == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("dispatcher: select");
            break;
        }

        /* 1. Проверяем, не завершился ли какой-либо водитель аварийно (EOF на resp_fd) */
        for (int i = 0; i < MAX_DRIVERS; i++) {
            if (drivers[i].active && FD_ISSET(drivers[i].resp_fd, &read_fds)) {
                char probe;
                ssize_t r = read(drivers[i].resp_fd, &probe, 1);
                if (r <= 0) {
                    printf("\r\033[K[Система]: процесс driver PID %d завершился.\n",
                           (int)drivers[i].pid);
                    remove_driver_slot(&drivers[i]);
                    printf("taxi> ");
                    fflush(stdout);
                }
            }
        }

        /* 2. Обрабатываем пользовательский ввод из терминала */
        if (!stop_cli && FD_ISSET(STDIN_FILENO, &read_fds)) {
            if (fgets(input_buf, sizeof(input_buf), stdin) == NULL) {
                if (!stop_cli && feof(stdin)) {
                    printf("\n[Система]: получен EOF, завершение работы...\n");
                }
                break;
            }

            parse_and_execute(drivers, input_buf, &should_exit);

            if (!stop_cli && !should_exit) {
                printf("taxi> ");
                fflush(stdout);
            }
        }
    }

    if (stop_cli) {
        printf("\n[Система]: получен сигнал SIGINT, остановка всех водителей...\n");
    }

    shutdown_all_drivers(drivers);
    printf("Все процессы завершены. Выход.\n");
    return 0;
}