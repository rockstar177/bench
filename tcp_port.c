#include "tcp_port.h"
#include <sys/types.h>
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/select.h>
#include <time.h>

int tcp_open(tcp_port_t *p, const char *host, int port)
{
    struct addrinfo hints = {0};         /* «подсказки»: что ищем */
    hints.ai_family   = AF_UNSPEC;       /* IPv4 или IPv6 — неважно */
    hints.ai_socktype = SOCK_STREAM;     /* TCP */

    char port_str[8];
    snprintf(port_str, sizeof port_str, "%d", port);

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0)
        return -1;                       /* имя не нашлось */

    p->fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (p->fd < 0)
    {
        freeaddrinfo(res);
        return -2;
    }

    if (connect(p->fd, res->ai_addr, res->ai_addrlen) != 0)
    {
        close(p->fd); p->fd = -1;
        freeaddrinfo(res);
        return -3;                       /* не подключились */
    }
    freeaddrinfo(res);                   /* результат больше не нужен */
    return 0;
}
void tcp_close(tcp_port_t *p)
{
    //tcp_close: если p->fd >= 0 → close(p->fd) и p->fd = -1
    if(p->fd >= 0)
    {
        close(p->fd);
        p->fd = -1;
    }
}
int tcp_write(tcp_port_t *p, const void *buf, int n)
{
    //tcp_write: send(p->fd, buf, n, 0)
    //вернуть, что она вернула
    return send(p->fd,buf,n ,0);
}
static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
int  tcp_read (tcp_port_t *p, void *buf, int n, int timeout_ms)  /* сколько принято, 0 — тайм-аут */
{

    unsigned char* buffer = buf;
    int total = 0;
    long long deadline = now_ms() + timeout_ms;
    while(total < n)
    {
        long long left = deadline - now_ms();
        if (left <= 0)
            break;
        struct timeval tv = { (time_t)(left / 1000), (suseconds_t)((left % 1000) * 1000) };
        fd_set rf;
        FD_ZERO(&rf);            /* очистить набор */
        FD_SET(p->fd, &rf);      /* добавить наш сокет */
        if (select(p->fd + 1, &rf, NULL, NULL, &tv) <= 0)
            break;
        int r = recv(p->fd, buffer + total, n - total, 0);
        if (r == 0)
            return -1;
        if (r < 0)
            break;
        total += (size_t)r;
    }
    return total;
}
int  tcp_ok(tcp_port_t *p)
{
    //tcp_ok: вернуть p->fd >= 0;
    return p->fd >= 0;
}