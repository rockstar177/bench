/* et5410.c — см. et5410.h */
#include "et5410.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
  static void sleep_ms(int ms) { Sleep((DWORD)ms); }
#else
  #include <unistd.h>
  static void sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
#endif

int et5410_ok(const et5410_t *et) { return port_ok(et->port); }

/* строка до '\r'/'\n'; пустые переводы строки в начале пропускаются */
static int read_line(et5410_t *et, char *buf, size_t sz, int timeout_ms)
{
    size_t n = 0;
    while (n + 1 < sz) {
        char c;
        if (port_read(et->port, &c, 1, timeout_ms) != 1) break;
        if (c == '\r' || c == '\n') { if (n > 0) break; else continue; }
        buf[n++] = c;
    }
    buf[n] = '\0';
    return (int)n;
}

int et5410_cmd(et5410_t *et, const char *cmd, char *resp, size_t sz, int timeout_ms)
{
    if (!port_ok(et->port)) return -1;
    char line[160];
    int m = snprintf(line, sizeof line, "%s\n", cmd);
    port_flush_rx(et->port);
    if (port_write(et->port, line, (size_t)m) != 0) {
        if (et->debug) fprintf(stderr, "[ET TX FAIL] %s\n", cmd);
        return -1;
    }
    if (et->debug) fprintf(stderr, "[ET TX] %s\n", cmd);
    if (resp) {
        int n = read_line(et, resp, sz, timeout_ms);
        if (et->debug) fprintf(stderr, "[ET RX] (%d) %s\n", n, n > 0 ? resp : "<нет ответа>");
        return n;
    }
    return 0;
}

int et5410_ctrl(et5410_t *et, const char *cmd)
{
    char r[64];
    for (int attempt = 0; attempt < 2; attempt++) {
        r[0] = '\0';
        et5410_cmd(et, cmd, r, sizeof r, 400);
        if (strstr(r, "success")) return 1;
        sleep_ms(60);                         /* пауза перед повтором (потери байтов на CH340) */
    }
    return 0;
}

int et5410_open(et5410_t *et, const char *dev)
{
    et->idn[0] = '\0';
    et->port = port_open(dev, 9600);
    if (!port_ok(et->port)) return -1;

    /* при автопоиске прибор мог получить мусор на чужой скорости:
       пустая строка закрывает недочитанную команду, затем *IDN? с одним повтором */
    char r[96] = "";
    port_write(et->port, "\n", 1);
    sleep_ms(80);
    for (int attempt = 0; attempt < 2 && !strstr(r, "ET54"); attempt++) {
        r[0] = '\0';
        et5410_cmd(et, "*IDN?", r, sizeof r, 400);
    }
    if (!strstr(r, "ET54")) { et5410_close(et); return -2; }
    snprintf(et->idn, sizeof et->idn, "%s", r);
    return 0;
}

void et5410_close(et5410_t *et)
{
    port_close(et->port);
    et->port = PORT_BAD;
}
