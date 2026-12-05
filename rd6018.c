/* rd6018.c — см. rd6018.h */
#include "rd6018.h"
#include <stdlib.h>

/* номера регистров */
enum {
    REG_MODEL    = 0,
    REG_SERIAL   = 1,   /* 2 регистра */
    REG_FW       = 3,
    REG_TEMP_SGN = 4,
    REG_TEMP     = 5,
    REG_V_SET    = 8,
    REG_I_SET    = 9,
    REG_V_OUT    = 10,
    REG_I_OUT    = 11,
    REG_P_OUT    = 13,
    REG_V_IN     = 14,
    REG_PROTECT  = 16,
    REG_CVCC     = 17,
    REG_OUTPUT   = 18,
    REG_PRESET   = 19,
    REG_OVP      = 82,
    REG_OCP      = 83,
};

/* физическая величина -> сотые доли, с округлением и ограничением диапазона */
static int to_centi(double x, double max, uint16_t *out)
{
    if (!(x >= 0 && x <= max)) return MB_ERR_ARG;   /* отсекает и NaN: сравнения с ним ложны */
    *out = (uint16_t)(x * 100.0 + 0.5);
    return MB_OK;
}

int rd6018_open(rd6018_t *rd, const char *dev, int baud, uint8_t addr)
{
    rd->addr          = addr ? addr : 1;
    rd->mb.port       = port_open(dev, baud);
    rd->mb.timeout_ms = 200;
    rd->mb.retries    = 1;
    rd->mb.debug      = getenv("RD6018_DEBUG") != NULL;
    rd->mb.last_exc   = 0;
    if (!port_ok(rd->mb.port)) return RD6018_ERR_OPEN;

    /* проверка ID без повторов: при автопоиске порт может оказаться чужим */
    uint16_t r[4];
    rd->mb.retries = 0;
    int err = mb_read_regs(&rd->mb, rd->addr, REG_MODEL, 4, r);
    rd->mb.retries = 1;
    if (err != MB_OK) { rd6018_close(rd); return err; }

    rd->model  = r[0];
    rd->serial = (uint32_t)r[1] << 16 | r[2];
    rd->fw     = r[3];
    if (rd->model != RD6018_ID) { rd6018_close(rd); return RD6018_ERR_MODEL; }
    return MB_OK;
}
int rd6018_open_tcp(rd6018_t *rd, const char *host, int port, uint8_t addr)
{
    rd->addr = addr ? addr : 1;
    if (mb_open_tcp(&rd->mb, host, port) != MB_OK) return RD6018_ERR_OPEN;
    rd->mb.port    = PORT_BAD;   /* memset сделал 0, а 0 — настоящий дескриптор (stdin) */
    rd->mb.retries = 1;
    rd->mb.debug   = getenv("RD6018_DEBUG") != NULL;
    /* проверка ID без повторов: при автопоиске порт может оказаться чужим */
    uint16_t r[4];
    rd->mb.retries = 0;
    int err = mb_read_regs(&rd->mb, rd->addr, REG_MODEL, 4, r);
    rd->mb.retries = 1;
    if (err != MB_OK) { rd6018_close(rd); return err; }

    rd->model  = r[0];
    rd->serial = (uint32_t)r[1] << 16 | r[2];
    rd->fw     = r[3];
    if (rd->model != RD6018_ID) { rd6018_close(rd); return RD6018_ERR_MODEL; }
    return MB_OK;
}
void rd6018_close(rd6018_t *rd)
{
    if (rd->mb.use_tcp)
        tcp_close(&rd->mb.tcp);
    else
        port_close(rd->mb.port);
    rd->mb.port = PORT_BAD;
}

int rd6018_read_status(rd6018_t *rd, rd6018_status_t *st)
{
    /* регистры 4..19 одним запросом: 16 штук, ответ 37 байт */
    enum { FIRST = REG_TEMP_SGN, COUNT = REG_PRESET - REG_TEMP_SGN + 1 };
    uint16_t r[COUNT];
    int err = mb_read_regs(&rd->mb, rd->addr, FIRST, COUNT, r);
    if (err != MB_OK) return err;

    #define R(reg) r[(reg) - FIRST]
    st->temp_c  = R(REG_TEMP_SGN) ? -(double)R(REG_TEMP) : (double)R(REG_TEMP);
    st->v_set   = R(REG_V_SET) / 100.0;
    st->i_set   = R(REG_I_SET) / 100.0;
    st->v_out   = R(REG_V_OUT) / 100.0;
    st->i_out   = R(REG_I_OUT) / 100.0;
    st->p_out   = R(REG_P_OUT) / 100.0;
    st->v_in    = R(REG_V_IN)  / 100.0;
    st->protect = R(REG_PROTECT);
    st->cc      = R(REG_CVCC);
    st->output  = R(REG_OUTPUT);
    st->preset  = R(REG_PRESET);
    #undef R
    return MB_OK;
}

int rd6018_set_voltage(rd6018_t *rd, double v)
{
    uint16_t raw;
    int err = to_centi(v, RD6018_VMAX, &raw);
    return err ? err : mb_write_reg(&rd->mb, rd->addr, REG_V_SET, raw);
}

int rd6018_set_current(rd6018_t *rd, double a)
{
    uint16_t raw;
    int err = to_centi(a, RD6018_IMAX, &raw);
    return err ? err : mb_write_reg(&rd->mb, rd->addr, REG_I_SET, raw);
}

int rd6018_output(rd6018_t *rd, int on)
{
    return mb_write_reg(&rd->mb, rd->addr, REG_OUTPUT, on ? 1 : 0);
}

int rd6018_set_ovp(rd6018_t *rd, double v)
{
    uint16_t raw;
    int err = to_centi(v, 62.00, &raw);
    return err ? err : mb_write_reg(&rd->mb, rd->addr, REG_OVP, raw);
}

int rd6018_set_ocp(rd6018_t *rd, double a)
{
    uint16_t raw;
    int err = to_centi(a, 18.50, &raw);
    return err ? err : mb_write_reg(&rd->mb, rd->addr, REG_OCP, raw);
}

int rd6018_read_ovp_ocp(rd6018_t *rd, double *ovp, double *ocp)
{
    uint16_t r[2];
    int err = mb_read_regs(&rd->mb, rd->addr, REG_OVP, 2, r);
    if (err != MB_OK) return err;
    if (ovp) *ovp = r[0] / 100.0;
    if (ocp) *ocp = r[1] / 100.0;
    return MB_OK;
}

const char *rd6018_strerror(int err)
{
    if (err == RD6018_ERR_MODEL) return "на порту не RD6018 (другой ID модели)";
    if (err == RD6018_ERR_OPEN)  return "не удалось открыть порт (нет устройства или нет прав)";
    return mb_strerror(err);
}
