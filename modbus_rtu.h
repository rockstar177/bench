/* modbus_rtu.h — минимальный Modbus RTU master: функции 03 и 06
 *
 * Только то, что нужно приборам вроде Riden: чтение подряд идущих
 * holding-регистров и запись одного регистра. Блокирующие вызовы.
 */
#ifndef MODBUS_RTU_H
#define MODBUS_RTU_H

#include <stdint.h>
#include "serial_port.h"

/* коды возврата */
#define MB_OK          0
#define MB_ERR_IO     -1   /* не удалось записать в порт */
#define MB_ERR_TIMEOUT -2  /* ответ не пришёл или пришёл не целиком */
#define MB_ERR_CRC    -3   /* контрольная сумма ответа не сошлась */
#define MB_ERR_FRAME  -4   /* чужой адрес/функция/длина */
#define MB_ERR_EXC    -5   /* прибор вернул исключение Modbus (см. mb->last_exc) */
#define MB_ERR_ARG    -6   /* неверные аргументы */

typedef struct {
    port_t port;
    int    timeout_ms;     /* ожидание ответа, по умолчанию 200 */
    int    retries;        /* повторов после неудачи, по умолчанию 1 */
    int    debug;          /* 1 = печатать кадры в stderr */
    int    last_exc;       /* код последнего исключения Modbus */
} modbus_t;

uint16_t mb_crc16(const uint8_t *p, int n);

/* 0x03: прочитать count регистров начиная с reg в out[] */
int mb_read_regs(modbus_t *mb, uint8_t addr, uint16_t reg, uint16_t count, uint16_t *out);

/* 0x06: записать одно значение в регистр reg */
int mb_write_reg(modbus_t *mb, uint8_t addr, uint16_t reg, uint16_t value);

const char *mb_strerror(int err);

#endif
