/* serial_port.c — см. serial_port.h */
#include "serial_port.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32 /* ================================ Windows ================================ */

int port_ok(port_t p) { return p != INVALID_HANDLE_VALUE; }

port_t port_open(const char *dev, int baud)
{
    char path[64];
    if (strncmp(dev, "\\\\.\\", 4) == 0) snprintf(path, sizeof path, "%s", dev);
    else                                 snprintf(path, sizeof path, "\\\\.\\%s", dev);

    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return PORT_BAD;

    DCB dcb; memset(&dcb, 0, sizeof dcb); dcb.DCBlength = sizeof dcb;
    GetCommState(h, &dcb);
    dcb.BaudRate = (DWORD)baud;
    dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE; dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE; dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE; dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fInX = FALSE; dcb.fOutX = FALSE;
    if (!SetCommState(h, &dcb)) { CloseHandle(h); return PORT_BAD; }

    /* ReadFile возвращается сразу с тем, что есть; тайм-аут считаем сами */
    COMMTIMEOUTS to; memset(&to, 0, sizeof to);
    to.ReadIntervalTimeout = MAXDWORD;
    SetCommTimeouts(h, &to);
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return h;
}

void port_close(port_t p) { if (port_ok(p)) CloseHandle(p); }

int port_write(port_t p, const void *buf, size_t n)
{
    DWORD wr = 0;
    if (!WriteFile(p, buf, (DWORD)n, &wr, NULL) || wr != (DWORD)n) return -1;
    return 0;
}

int port_read(port_t p, void *buf, size_t n, int timeout_ms)
{
    unsigned char *b = buf;
    size_t got_total = 0;
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeout_ms;
    while (got_total < n) {
        DWORD got = 0;
        if (ReadFile(p, b + got_total, (DWORD)(n - got_total), &got, NULL) && got > 0) {
            got_total += got;
        } else {
            if (GetTickCount64() >= deadline) break;
            Sleep(1);
        }
    }
    return (int)got_total;
}

void port_flush_rx(port_t p) { PurgeComm(p, PURGE_RXCLEAR); }

#else /* ================================ POSIX / Linux ================================ */

#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/select.h>
#include <time.h>

int port_ok(port_t p) { return p >= 0; }

static speed_t baud_const(int baud)
{
    switch (baud) {
    case 9600:   return B9600;
    case 19200:  return B19200;
    case 38400:  return B38400;
    case 57600:  return B57600;
    case 115200: return B115200;
    default:     return 0;
    }
}

port_t port_open(const char *dev, int baud)
{
    speed_t sp = baud_const(baud);
    if (!sp) return PORT_BAD;

    int fd = open(dev, O_RDWR | O_NOCTTY);
    if (fd < 0) return PORT_BAD;

    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) { close(fd); return PORT_BAD; }
    cfmakeraw(&tio);
    cfsetispeed(&tio, sp);
    cfsetospeed(&tio, sp);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~(CRTSCTS | CSTOPB | PARENB);
    tio.c_cflag  = (tio.c_cflag & ~CSIZE) | CS8;
    tio.c_cc[VMIN]  = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) != 0) { close(fd); return PORT_BAD; }
    tcflush(fd, TCIOFLUSH);
    return fd;
}

void port_close(port_t p) { if (port_ok(p)) close(p); }

int port_write(port_t p, const void *buf, size_t n)
{
    const unsigned char *b = buf;
    while (n > 0) {
        ssize_t w = write(p, b, n);
        if (w <= 0) return -1;
        b += w; n -= (size_t)w;
    }
    tcdrain(p);                    /* дождаться, пока байты реально уйдут в линию */
    return 0;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int port_read(port_t p, void *buf, size_t n, int timeout_ms)
{
    unsigned char *b = buf;
    size_t got_total = 0;
    long long deadline = now_ms() + timeout_ms;
    while (got_total < n) {
        long long left = deadline - now_ms();
        if (left <= 0) break;
        fd_set rf; FD_ZERO(&rf); FD_SET(p, &rf);
        struct timeval tv = { (time_t)(left / 1000), (suseconds_t)((left % 1000) * 1000) };
        if (select(p + 1, &rf, NULL, NULL, &tv) <= 0) break;
        ssize_t r = read(p, b + got_total, n - got_total);
        if (r <= 0) break;
        got_total += (size_t)r;
    }
    return (int)got_total;
}

void port_flush_rx(port_t p) { tcflush(p, TCIFLUSH); }

#endif
