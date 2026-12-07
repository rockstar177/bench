#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define sock_close(fd)  closesocket(fd)
#define sock_err()      WSAGetLastError()
#define ERR_INPROGRESS  WSAEWOULDBLOCK
#define SEND_FLAGS      0
#else //Linux
#include <sys/types.h>
#include <sys/socket.h>
#include <errno.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/select.h>
#include <time.h>
#include <fcntl.h>
#define sock_close(fd)  close(fd)
#define sock_err()      errno
#define ERR_INPROGRESS  EINPROGRESS
#define SEND_FLAGS      MSG_NOSIGNAL
#endif
#include "tcp_port.h"
#include <stdio.h>
static void sock_nonblock(int fd,int on)
{
#ifdef _WIN32
    u_long mode = on;
    ioctlsocket(fd,FIONBIO, &mode);
#else
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd,F_SETFL , on ? (fl | O_NONBLOCK): (fl & ~O_NONBLOCK));
#endif
}
static long long now_ms(void)
{
#ifdef _WIN32
    return (long long)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
#endif
}
int tcp_init(void)
{
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
#else
    return 0;
#endif
}
void tcp_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}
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
    sock_nonblock(p->fd, 1);       /* connect не будет ждать */

    int rc = connect(p->fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && sock_err() != ERR_INPROGRESS) { tcp_close(p); return -3; }

    if (rc != 0) {                                   /* соединение идёт — ждём до 1,5 с */
        fd_set wf;
        FD_ZERO(&wf);
        FD_SET(p->fd, &wf);                          /* набор НА ЗАПИСЬ */
        struct timeval tv = { 1, 500000 };
        if (select(p->fd + 1, NULL, &wf, NULL, &tv) <= 0) { tcp_close(p); return -4; }

        int err = 0;
        socklen_t len = sizeof err;
        getsockopt(p->fd, SOL_SOCKET, SO_ERROR, (char*)&err, &len);
        if (err != 0) { tcp_close(p); return -5; }   /* порт закрыт или хост недоступен */
    }

    sock_nonblock(p->fd, 0);                   /* обратно в блокирующий режим */
    return 0;
}
void tcp_close(tcp_port_t *p)
{
    if (p->fd >= 0)
    {
        sock_close(p->fd);
        p->fd = -1;
    }
}
int tcp_write(tcp_port_t *p, const void *buf, int n)
{
    //tcp_write: send(p->fd, buf, n, 0)
    //вернуть, что она вернула
    return send(p->fd, (const char *)buf, n, SEND_FLAGS);
}

int tcp_read(tcp_port_t *p, void *buf, int n, int timeout_ms)  /* сколько принято, 0 — тайм-аут */
{
    unsigned char *buffer = buf;
    int total = 0;
    long long deadline = now_ms() + timeout_ms;
    while (total < n)
    {
        long long left = deadline - now_ms();
        if (left <= 0)
            break;
        struct timeval tv = { (long)(left / 1000), (long)((left % 1000) * 1000) };
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(p->fd, &rf);
        if (select(p->fd + 1, &rf, NULL, NULL, &tv) <= 0) break;
        int r = recv(p->fd, (char *)buffer + total, n - total, 0);
        if (r == 0)
            return -1;          /* донгл закрыл соединение */
        if (r < 0)
            break;
        total += r;
    }
    return total;
}
int  tcp_ok(tcp_port_t *p)
{
    return p->fd >= 0;
}