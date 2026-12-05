#include "modbus_rtu.h"
#include <string.h>
#include <stdio.h>
int mb_tcp_transact(modbus_t *mb, const uint8_t *req, int req_len, uint8_t *resp, int resp_len)
{
    unsigned char hdr[7];
    mb->tid++;
    unsigned char buffer[17];
    if(req_len > (int)sizeof(buffer)-6)
        return MB_ERR_FRAME;
    //Собрать в буфере кадр: номер (старший байт первым), 00 00, длина = req_len, затем копия req
    buffer[0] = mb->tid >> 8;    // номер, сначала старший байт
    buffer[1] = mb->tid & 0xff;  // номер, затем младший
    buffer[2] = 0;               // протокол
    buffer[3] = 0;
    buffer[4] = req_len >> 8;    // длина
    buffer[5] = req_len & 0xff;
    for (int i = 0; i < req_len; i++)
        buffer[6+i] = req[i];
    if(tcp_write(&mb->tcp, buffer, 6 + req_len) != 6 + req_len)
        return MB_ERR_IO;
    if(tcp_read(&mb->tcp, hdr, 7, mb->timeout_ms) !=7)
        return MB_ERR_TIMEOUT;
    uint16_t rtid = (hdr[0] << 8) | hdr[1];
    if (rtid != mb->tid || hdr[2] != 0 || hdr[3] != 0)
        return MB_ERR_FRAME;
    int len = (hdr[4] << 8) | hdr[5];      /* сколько байт после заголовка длины */
    if (len < 2 || len > resp_len)          /* адрес + функция минимум; не больше буфера */
        return MB_ERR_FRAME;
    resp[0] = hdr[6];                       /* адрес уже пришёл в заголовке */
    if (tcp_read(&mb->tcp, resp + 1, len - 1, mb->timeout_ms) != len - 1)
        return MB_ERR_TIMEOUT;              /* дочитать функцию и данные */
    if (resp[0] != req[0] || (resp[1] & 0x7F) != req[1])
        return MB_ERR_FRAME;                /* ответ не на наш запрос */
    if (resp[1] & 0x80) {                   /* исключение Modbus */
        mb->last_exc = resp[2];
        return MB_ERR_EXC;
    }
    return MB_OK;

}
int mb_open_tcp(modbus_t *mb, const char *host, int port)
{
    memset(mb,0,sizeof *mb);
    mb->use_tcp = 1;
    mb->tid = 0;
    mb->timeout_ms = 1000;
    if(tcp_open(&mb->tcp, host, port) != 0)
        return MB_ERR_IO;
    return MB_OK;
}
