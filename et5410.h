/* et5410.h — драйвер электронной нагрузки East Tester ET5410A+ (SCPI-подобный, 9600 8N1, '\n')
 *
 * Логика обмена перенесена из et5410_gui.c без изменений по смыслу:
 *   - перед командой входной буфер очищается;
 *   - ответ — одна строка до '\r' или '\n';
 *   - управляющая команда ждёт "success", при сбое — один повтор.
 */
#ifndef ET5410_H
#define ET5410_H

#include <stddef.h>
#include "serial_port.h"

typedef struct {
    port_t port;
    int    debug;          /* 1 = печать обмена в stderr */
    char   idn[96];        /* ответ на *IDN? */
} et5410_t;

/* открыть порт и проверить, что это ET54xx. 0 = ок, -1 = порт не открылся, -2 = не тот прибор */
int  et5410_open(et5410_t *et, const char *dev);
void et5410_close(et5410_t *et);
int  et5410_ok(const et5410_t *et);

/* команда с ответом (resp != NULL) или без. Возвращает длину ответа, 0 — нет ответа, -1 — ошибка записи */
int  et5410_cmd(et5410_t *et, const char *cmd, char *resp, size_t sz, int timeout_ms);

/* управляющая команда: 1 = прибор ответил success, 0 = нет */
int  et5410_ctrl(et5410_t *et, const char *cmd);

#endif
