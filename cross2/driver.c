#define _DEFAULT_SOURCE

#include "driver.h"
#include "protocol.h"
#include "ipc_pipe.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/timerfd.h>

static volatile sig_atomic_t stop_driver = 0;

static void handle_driver_sigint(int sig) {
    (void)sig;
    stop_driver = 1;
}

static int setup_driver_signals(void) {
    /* Игнорируем SIGINT в потомке: остановкой управляет родительский CLI
     * через CMD_SHUTDOWN (но при SIGTERM выходим штатно) */
    struct sigaction sa_ign;
    memset(&sa_ign, 0, sizeof(sa_ign));
    sa_ign.sa_handler = SIG_IGN;
    sigemptyset(&sa_ign.sa_mask);
    if (sigaction(SIGINT, &sa_ign, NULL) == -1) {
        return -1;
    }

    struct sigaction sa_term;
    memset(&sa_term, 0, sizeof(sa_term));
    sa_term.sa_handler = handle_driver_sigint;
    sigemptyset(&sa_term.sa_mask);
    sa_term.sa_flags = 0;
    if (sigaction(SIGTERM, &sa_term, NULL) == -1) {
        return -1;
    }

    return 0;
}

/* Запрашивает у ядра остаток времени до срабатывания timerfd (в секундах) */
static uint32_t get_remaining_seconds(int timer_fd) {
    struct itimerspec curr;
    if (timerfd_gettime(timer_fd, &curr) == -1) {
        return 0;
    }

    uint32_t rem = (uint32_t)curr.it_value.tv_sec;
    if (curr.it_value.tv_nsec > 0) {
        rem += 1U; /* Округляем вверх, чтобы при остатке < 1с не возвращать Busy 0 */
    }
    return rem;
}

/* Запускает однократный таймер ядра на task_seconds секунд */
static int arm_task_timer(int timer_fd, uint32_t task_seconds) {
    struct itimerspec spec;
    memset(&spec, 0, sizeof(spec));
    spec.it_value.tv_sec  = (time_t)task_seconds;
    spec.it_value.tv_nsec = 0;
    /* it_interval оставляем нулевым — таймер одноразовый (one-shot) */

    return timerfd_settime(timer_fd, 0, &spec, NULL); // оставляет spec.it_interval обнулённым
}

/* главный событийный цикл процесса-водителя */
int driver_process_main(int cmd_read_fd, int resp_write_fd) {
    if (setup_driver_signals() == -1) {
        close(cmd_read_fd);
        close(resp_write_fd);
        return 1;
    }

    /* Создаём файловый дескриптор таймера на базе монотонных часов ядра */
    int timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (timer_fd == -1) {
        perror("driver: timerfd_create");
        close(cmd_read_fd);
        close(resp_write_fd);
        return 1;
    }

    if (cmd_read_fd >= FD_SETSIZE || timer_fd >= FD_SETSIZE) {
        fprintf(stderr, "driver: превышен лимит FD_SETSIZE для select().\n");
        close(timer_fd);
        close(cmd_read_fd);
        close(resp_write_fd);
        return 1;
    }

    int is_busy = 0; // текущее состояние водителя
    int max_fd = (cmd_read_fd > timer_fd) ? cmd_read_fd : timer_fd; // максимальный номер из cmd_read_fd и timer_fd для первого аргумента select()

    fd_set master_fds; // эталонная битовая маска отслеживаемых дескрипторов
    FD_ZERO(&master_fds);
    FD_SET(cmd_read_fd, &master_fds);
    FD_SET(timer_fd, &master_fds);

    /* Главный цикл событий водителя на базе select() (без активного ожидания) */
    while (!stop_driver) {
        fd_set read_fds = master_fds; // рабочая копия маски, передаваемая в select() на каждой итерации (так как select() перезаписывает переданный набор

        int ready = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (ready == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("driver: select");
            break;
        }

        /* 1. Сработал таймер выполнения задачи -> водитель снова свободен */
        if (FD_ISSET(timer_fd, &read_fds)) {
            uint64_t expirations = 0;
            ssize_t r = read(timer_fd, &expirations, sizeof(expirations));
            if (r == (ssize_t)sizeof(expirations)) {
                is_busy = 0;
            }
        }

        /* 2. Поступила команда от опорного пункта (CLI) */
        if (FD_ISSET(cmd_read_fd, &read_fds)) {
            DriverCmd cmd;
            int status = ipc_read_full(cmd_read_fd, &cmd, sizeof(cmd));
            if (status <= 0) {
                /* Родительский CLI закрыл канал или завершился */
                break;
            }

            if (cmd.type == CMD_SHUTDOWN) {
                break;
            }

            DriverResp resp;
            memset(&resp, 0, sizeof(resp));

            if (cmd.type == CMD_SEND_TASK) {
                if (is_busy) {
                    resp.code        = RESP_BUSY;
                    resp.rem_seconds = get_remaining_seconds(timer_fd);
                } else {
                    if (arm_task_timer(timer_fd, cmd.task_seconds) == -1) {
                        perror("driver: timerfd_settime");
                        break;
                    }
                    is_busy          = 1;
                    resp.code        = RESP_OK;
                    resp.rem_seconds = cmd.task_seconds;
                }
            } else if (cmd.type == CMD_GET_STATUS) {
                if (is_busy) {
                    resp.code        = RESP_BUSY;
                    resp.rem_seconds = get_remaining_seconds(timer_fd);
                } else {
                    resp.code        = RESP_AVAILABLE;
                    resp.rem_seconds = 0;
                }
            }

            if (ipc_write_full(resp_write_fd, &resp, sizeof(resp)) == -1) {
                break;
            }
        }
    }

    close(timer_fd);
    close(cmd_read_fd);
    close(resp_write_fd);
    return 0;
}