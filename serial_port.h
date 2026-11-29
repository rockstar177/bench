/* serial_port.h — кросс-платформенный последовательный порт (Linux / Windows)
 *
 * Тот же подход, что в et5410_gui.c, но вынесен отдельно и работает
 * с байтами, а не со строками: нужен для бинарных протоколов (Modbus RTU).
 */
#ifndef SERIAL_PORT_H
#define SERIAL_PORT_H

#include <stddef.h>

#ifdef _WIN32
  #include <windows.h>
  typedef HANDLE port_t;
  #define PORT_BAD INVALID_HANDLE_VALUE
#else
  typedef int port_t;
  #define PORT_BAD (-1)
#endif

int    port_ok(port_t p);

/* открыть порт: 8N1, без управления потоком. baud: 9600, 19200, 38400, 57600, 115200 */
port_t port_open(const char *dev, int baud);
void   port_close(port_t p);

/* записать n байт целиком; 0 = успех, -1 = ошибка */
int    port_write(port_t p, const void *buf, size_t n);

/* прочитать ровно n байт или меньше, если истёк тайм-аут.
 * Возвращает число реально прочитанных байт. */
int    port_read(port_t p, void *buf, size_t n, int timeout_ms);

/* выбросить всё, что лежит во входном буфере */
void   port_flush_rx(port_t p);

#endif
