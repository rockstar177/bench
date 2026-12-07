#pragma once

typedef struct { int fd; } tcp_port_t;

int  tcp_open (tcp_port_t *p, const char *host, int port);   /* 0 — ок, <0 — ошибка */
void tcp_close(tcp_port_t *p);
int  tcp_write(tcp_port_t *p, const void *buf, int n);
int  tcp_read (tcp_port_t *p, void *buf, int n, int timeout_ms);  /* сколько принято, 0 — тайм-аут */
int  tcp_ok   (tcp_port_t *p);
#ifdef _WIN32
    int tcp_init(void);
    void tcp_cleanup(void);
#endif