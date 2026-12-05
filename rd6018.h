/* rd6018.h — драйвер лабораторного БП Riden RD6018 (Modbus RTU)
 *
 * Карта регистров (как в драйвере sigrok rdtech-dps; проверено на живом
 * блоке для регистров 0..3):
 *    0  модель (60181 = RD6018)          10  V-OUT, /100 В
 *  1-2  серийный номер, u32 big-endian   11  I-OUT, /100 А
 *    3  версия прошивки (139 = 1.39)     13  P-OUT, /100 Вт
 *    4  знак внутр. температуры, °C      14  V-IN,  /100 В
 *    5  внутр. температура, °C           16  защита: 0 нет, 1 OVP, 2 OCP
 *    8  V-SET, /100 В                    17  0 = CV, 1 = CC
 *    9  I-SET, /100 А                    18  выход: 0 выкл, 1 вкл
 *   82  OVP, /100 В                      19  номер ячейки памяти
 *   83  OCP, /100 А
 */
#ifndef RD6018_H
#define RD6018_H

#include <stdint.h>
#include "modbus_rtu.h"

#define RD6018_ID     60181
#define RD6018_VMAX   61.00    /* В, предел уставки */
#define RD6018_IMAX   18.10    /* А, предел уставки */

typedef struct {
    modbus_t mb;
    uint8_t  addr;             /* адрес Modbus, по умолчанию 1 */
    int      model;            /* регистр 0 */
    uint32_t serial;           /* регистры 1-2 */
    int      fw;               /* регистр 3 */
} rd6018_t;

typedef struct {
    double v_set, i_set;       /* уставки */
    double v_out, i_out, p_out;/* измерения на выходе */
    double v_in;               /* входное напряжение */
    double temp_c;             /* температура внутри блока */
    int    protect;            /* 0 нет, 1 OVP, 2 OCP */
    int    cc;                 /* 0 = CV, 1 = CC */
    int    output;             /* 0 выкл, 1 вкл */
    int    preset;             /* текущая ячейка памяти */
} rd6018_status_t;

/* открыть порт и проверить, что на нём RD6018. 0 = ок, иначе MB_ERR_*, RD6018_ERR_OPEN или RD6018_ERR_MODEL */
int  rd6018_open(rd6018_t *rd, const char *dev, int baud, uint8_t addr);
int  rd6018_open_tcp(rd6018_t *rd, const char *host, int port, uint8_t addr);
void rd6018_close(rd6018_t *rd);

/* прочитать все «живые» регистры одним запросом */
int  rd6018_read_status(rd6018_t *rd, rd6018_status_t *st);

int  rd6018_set_voltage(rd6018_t *rd, double v);
int  rd6018_set_current(rd6018_t *rd, double a);
int  rd6018_output(rd6018_t *rd, int on);

int  rd6018_set_ovp(rd6018_t *rd, double v);
int  rd6018_set_ocp(rd6018_t *rd, double a);
int  rd6018_read_ovp_ocp(rd6018_t *rd, double *ovp, double *ocp);

#define RD6018_ERR_MODEL (-100)
#define RD6018_ERR_OPEN  (-101)

const char *rd6018_strerror(int err);

#endif
