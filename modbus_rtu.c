/* modbus_rtu.c — см. modbus_rtu.h */
#include "modbus_rtu.h"
#include <stdio.h>

uint16_t mb_crc16(const uint8_t *p, int n)
{
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    return crc;
}

static void dump(const char *tag, const uint8_t *b, int n)
{
    fprintf(stderr, "[%s]", tag);
    for (int i = 0; i < n; i++) fprintf(stderr, " %02X", b[i]);
    fprintf(stderr, "%s\n", n ? "" : " <пусто>");
}

/* один обмен: отправить req (CRC добавляем тут), принять ответ ожидаемой длины.
 * Длина нормального ответа известна заранее; исключение — всегда 5 байт. */
static int transact(modbus_t *mb, uint8_t *req, int req_len, uint8_t *resp, int resp_len)
{
    uint16_t c = mb_crc16(req, req_len);
    req[req_len]     = c & 0xFF;          /* CRC: младший байт первым */
    req[req_len + 1] = c >> 8;
    req_len += 2;

    port_flush_rx(mb->port);              /* выкинуть мусор от прошлых обменов */
    if (mb->debug) dump("TX", req, req_len);
    if (port_write(mb->port, req, (size_t)req_len) != 0) return MB_ERR_IO;

    /* сначала 2 байта: адрес и функция — по ним понимаем, исключение это или нет */
    int n = port_read(mb->port, resp, 2, mb->timeout_ms);
    if (n < 2) { if (mb->debug) dump("RX", resp, n); return MB_ERR_TIMEOUT; }

    int want = (resp[1] & 0x80) ? 5 : resp_len;
    n += port_read(mb->port, resp + 2, (size_t)(want - 2), mb->timeout_ms);
    if (mb->debug) dump("RX", resp, n);
    if (n < want) return MB_ERR_TIMEOUT;

    if (mb_crc16(resp, want - 2) != (uint16_t)(resp[want - 2] | resp[want - 1] << 8))
        return MB_ERR_CRC;
    if (resp[0] != req[0] || (resp[1] & 0x7F) != req[1])
        return MB_ERR_FRAME;
    if (resp[1] & 0x80) { mb->last_exc = resp[2]; return MB_ERR_EXC; }
    return MB_OK;
}

static int with_retries(modbus_t *mb, uint8_t *req, int req_len, uint8_t *resp, int resp_len)
{
    int err = MB_ERR_TIMEOUT;
    for (int attempt = 0; attempt <= mb->retries; attempt++) {
        uint8_t r[16];                    /* transact портит req (дописывает CRC) — работаем с копией */
        for (int i = 0; i < req_len; i++) r[i] = req[i];
        if (mb->use_tcp)
            err = mb_tcp_transact(mb, r, req_len, resp, resp_len - 2);
        else
            err = transact(mb, r, req_len, resp, resp_len);
        if (err == MB_OK || err == MB_ERR_EXC) break;   /* исключение — осмысленный отказ, не повторяем */
    }
    return err;
}

int mb_read_regs(modbus_t *mb, uint8_t addr, uint16_t reg, uint16_t count, uint16_t *out)
{
    if (count == 0 || count > 125) return MB_ERR_ARG;
    uint8_t req[6] = { addr, 0x03, reg >> 8, reg & 0xFF, count >> 8, count & 0xFF };
    uint8_t resp[5 + 2 * 125];
    int resp_len = 5 + 2 * count;

    int err = with_retries(mb, req, 6, resp, resp_len);
    if (err != MB_OK) return err;
    if (resp[2] != 2 * count) return MB_ERR_FRAME;

    for (int i = 0; i < count; i++)
        out[i] = (uint16_t)(resp[3 + 2 * i] << 8 | resp[4 + 2 * i]);   /* big-endian */
    return MB_OK;
}

int mb_write_reg(modbus_t *mb, uint8_t addr, uint16_t reg, uint16_t value)
{
    uint8_t req[6] = { addr, 0x06, reg >> 8, reg & 0xFF, value >> 8, value & 0xFF };
    uint8_t resp[8];
    int err = with_retries(mb, req, 6, resp, 8);
    if (err != MB_OK) return err;
    /* ответ на 0x06 — эхо запроса */
    for (int i = 0; i < 6; i++) if (resp[i] != req[i]) return MB_ERR_FRAME;
    return MB_OK;
}

const char *mb_strerror(int err)
{
    switch (err) {
    case MB_OK:          return "ok";
    case MB_ERR_IO:      return "ошибка записи в порт";
    case MB_ERR_TIMEOUT: return "нет ответа (тайм-аут)";
    case MB_ERR_CRC:     return "ошибка CRC в ответе";
    case MB_ERR_FRAME:   return "неверный формат ответа";
    case MB_ERR_EXC:     return "прибор вернул исключение Modbus";
    case MB_ERR_ARG:     return "неверные аргументы";
    default:             return "неизвестная ошибка";
    }
}
