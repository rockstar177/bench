/* rdtest.c — консольная проверка драйвера rd6018
 *
 * Использование:
 *   rdtest [порт]                 статус блока
 *   rdtest [порт] set <В> <А>     задать напряжение и ток
 *   rdtest [порт] on | off        включить / выключить выход
 *   rdtest [порт] prot <В> <А>    задать OVP и OCP
 *   rdtest [порт] speed [N]       N опросов статуса подряд (по умолч. 100), замер скорости
 *
 * Порт по умолчанию: /dev/ttyUSB0 (Linux), COM3 (Windows); переменная RD6018_DEV.
 * Отладка обмена: RD6018_DEBUG=1
 *
 * Сборка:
 *   gcc -O2 -Wall -Wextra rdtest.c rd6018.c modbus_rtu.c serial_port.c -o rdtest
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <locale.h>
#include "rd6018.h"
#include "modbus_rtu.h"
#ifdef _WIN32
  #define DEV_DEFAULT "COM3"
#else
  #define DEV_DEFAULT "/dev/ttyUSB0"
#endif

static const char *prot_name(int p)
{
    return p == 0 ? "нет" : p == 1 ? "OVP" : p == 2 ? "OCP" : "?";
}

static int print_status(rd6018_t *rd)
{
    rd6018_status_t st;
    int err = rd6018_read_status(rd, &st);
    if (err) { fprintf(stderr, "Ошибка чтения: %s\n", rd6018_strerror(err)); return 1; }

    printf("Уставка:  %6.2f В  %6.2f А\n", st.v_set, st.i_set);
    printf("Выход:    %6.2f В  %6.2f А  %7.2f Вт   [%s, %s]\n",
           st.v_out, st.i_out, st.p_out, st.output ? "ВКЛ" : "выкл", st.cc ? "CC" : "CV");
    printf("Вход:     %6.2f В   Температура: %.0f °C\n", st.v_in, st.temp_c);
    printf("Защита:   %s   Ячейка памяти: M%d\n", prot_name(st.protect), st.preset);

    double ovp, ocp;
    if (rd6018_read_ovp_ocp(rd, &ovp, &ocp) == MB_OK)
        printf("Пороги:   OVP %.2f В  OCP %.2f А\n", ovp, ocp);
    return 0;
}

#ifdef _WIN32
#include <windows.h>
static double now_s(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
#else
static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    tcp_init();
    setlocale(LC_NUMERIC, "C");            /* atof понимает точку */
    int ai = 1;
    const char *dev = getenv("RD6018_DEV");
    if (!dev) dev = DEV_DEFAULT;
    if (ai < argc && (argv[ai][0] == '/' || strncmp(argv[ai], "COM", 3) == 0))
        dev = argv[ai++];

    rd6018_t rd;
    const char *host = getenv("RD6018_HOST");   /* задан — по сети, нет — по USB */
    int err;
    if (host)
        err = rd6018_open_tcp(&rd, host, 502, 1);
    else
        err = rd6018_open(&rd, dev, 115200, 1);
    const char *where = host ? host : dev;      /* что печатать в сообщениях */
    if (err)
	{ 
		fprintf(stderr, "%s: %s\n", where, rd6018_strerror(err)); 
		tcp_cleanup(); 
		return 1; 
	}
    printf("RD6018 на %s, серийный %u, прошивка %d.%02d\n\n",
           where, rd.serial, rd.fw / 100, rd.fw % 100);
    const char *cmd = ai < argc ? argv[ai++] : "status";
    int rc = 0;

    if (!strcmp(cmd, "status")) {
        rc = print_status(&rd);

    } else if (!strcmp(cmd, "set") && ai + 1 < argc) {
        double v = atof(argv[ai]), a = atof(argv[ai + 1]);
        if ((err = rd6018_set_voltage(&rd, v)) || (err = rd6018_set_current(&rd, a))) {
            fprintf(stderr, "Не задано: %s\n", rd6018_strerror(err)); rc = 1;
        } else rc = print_status(&rd);

    } else if (!strcmp(cmd, "on") || !strcmp(cmd, "off")) {
        if ((err = rd6018_output(&rd, !strcmp(cmd, "on")))) {
            fprintf(stderr, "Ошибка: %s\n", rd6018_strerror(err)); rc = 1;
        } else rc = print_status(&rd);

    } else if (!strcmp(cmd, "prot") && ai + 1 < argc) {
        double v = atof(argv[ai]), a = atof(argv[ai + 1]);
        if ((err = rd6018_set_ovp(&rd, v)) || (err = rd6018_set_ocp(&rd, a))) {
            fprintf(stderr, "Не задано: %s\n", rd6018_strerror(err)); rc = 1;
        } else rc = print_status(&rd);

    } else if (!strcmp(cmd, "speed")) {
        int n = ai < argc ? atoi(argv[ai]) : 100, ok = 0;
        if (n <= 0) n = 100;
        rd6018_status_t st;
        double t0 = now_s();
        for (int k = 0; k < n; k++) if (rd6018_read_status(&rd, &st) == MB_OK) ok++;
        double dt = now_s() - t0;
        printf("%d запросов за %.2f с: %.1f запр/с, успешно %d\n", n, dt, n / dt, ok);

    } else {
        fprintf(stderr, "Команды: status | set <В> <А> | on | off | prot <В> <А> | speed [N]\n");
        rc = 2;
    }

    rd6018_close(&rd);
	tcp_cleanup();
    return rc;
}
