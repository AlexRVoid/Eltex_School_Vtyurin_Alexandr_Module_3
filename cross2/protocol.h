#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define MAX_DRIVERS        64
#define MAX_LINE_LEN       256
#define MAX_STATUS_TEXT    64
#define DRIVER_TIMEOUT_SEC 2

/* Коды команд от опорного пункта (CLI) к процессу-водителю */
enum DriverCmdType {
    CMD_SEND_TASK  = 1, /* Назначить задачу на task_timer секунд */
    CMD_GET_STATUS = 2, /* Запросить текущее состояние (Available / Busy <rem>) */
    CMD_SHUTDOWN   = 3  /* Штатно завершить работу процесса-водителя */
};

/* Коды ответов от процесса-водителя к опорному пункту */
enum DriverRespCode {
    RESP_OK        = 1, /* Задача успешно принята в работу */
    RESP_AVAILABLE = 2, /* Водитель свободен */
    RESP_BUSY      = 3  /* Водитель занят (осталось rem_seconds секунд) */
};

/* Фиксированное бинарное сообщение запроса (передаётся атомарно <= PIPE_BUF) */
typedef struct DriverCmd{
    uint8_t  type;         /* enum DriverCmdType */
    uint32_t task_seconds; /* Длительность задачи в секундах (для CMD_SEND_TASK) */
} DriverCmd;

/* Фиксированное бинарное сообщение ответа */
typedef struct DriverResp{
    uint8_t  code;         /* enum DriverRespCode */
    uint32_t rem_seconds;  /* Оставшееся время до освобождения (для RESP_BUSY) */
} DriverResp;

#endif /* PROTOCOL_H */