/* bench_gui.c — GTK4-стенд: электронная нагрузка ET5410A+ и лабораторный БП Riden RD6018
 *
 * Объединение et5410_gui.c (v2) и драйвера rd6018 в одну программу:
 *   + оба прибора в одном окне, каждый со своим опросом и переподключением
 *   + автопоиск портов: приборы опознаются по протоколу (*IDN? на 9600 / ID 60181 по Modbus на 115200),
 *     поэтому неважно, кто из них ttyUSB0, а кто ttyUSB1
 *   + нагрузочный тест: до 5 токов по очереди
 *   + таблица замеров пишет оба прибора и КПД = Pнагрузки / Pисточника
 *
 * Сборка (Linux):
 *   gcc -O2 -Wall bench_gui.c et5410.c rd6018.c modbus_rtu.c serial_port.c modbus_tcp.c tcp_port.c -o bench-gui \
 *       $(pkg-config --cflags --libs gtk4)
 *   gcc -O2 -Wall et5410_gui.c -o et5410-gui (pkg-config --cflags --libs gtk4 | string split -n ' ') #fish
 * Сборка (Windows, MSYS2 UCRT64):
 *   gcc -O2 -Wall bench_gui.c et5410.c rd6018.c modbus_rtu.c serial_port.c modbus_tcp.c tcp_port.c -o bench-gui.exe \
 *       $(pkg-config --cflags --libs gtk4) -mwindows
 * Запуск:
 *   ./bench-gui                         (порты ищутся сами)
 *   ET5410_DEV=/dev/ttyUSB1 RD6018_DEV=/dev/ttyUSB0 ./bench-gui   (задать вручную)
 *   Отладка обмена: ET5410_DEBUG=1, RD6018_DEBUG=1
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <locale.h>

#include "et5410.h"
#include "rd6018.h"

#ifndef _WIN32
  #include <glob.h>
#endif

#define LOAD_IMAX   40.0     /* максимальный ток нагрузки, А */
#define LET_STEPS   5        /* шагов в нагрузочном тесте */
#define RESCAN_US   (5 * G_USEC_PER_SEC)   /* повторный автопоиск отсутствующего прибора */

#define TRAN_TMIN_MS 50
#define TRAN_TMAX_MS 60000

/* шапка таблицы замеров (моноширинный текст) */
#define TBL_HEADER \
  "  №  Время     Uн,В    Iн,А   Pн,Вт   Uи,В    Iи,А   Pи,Вт  КПД,%  Примечание\n" \
  "------------------------------------------------------------------------------------\n"

/* ========================= автопоиск портов ========================= */

#define MAX_PORTS 32
typedef struct { char name[MAX_PORTS][32]; int n; } portlist_t;

static void list_ports(portlist_t *pl)
{
    pl->n = 0;
#ifdef _WIN32
    char target[256];
    for (int i = 1; i <= 64 && pl->n < MAX_PORTS; i++) {
        char name[16];
        snprintf(name, sizeof name, "COM%d", i);
        if (QueryDosDeviceA(name, target, sizeof target))      /* порт существует, не открывая его */
            snprintf(pl->name[pl->n++], 32, "%s", name);
    }
#else
    glob_t g;
    memset(&g, 0, sizeof g);
    int flags = 0;
    if (glob("/dev/ttyUSB*", flags, NULL, &g) == 0) flags = GLOB_APPEND;
    glob("/dev/ttyACM*", flags, NULL, &g);
    for (size_t i = 0; i < g.gl_pathc && pl->n < MAX_PORTS; i++)
        snprintf(pl->name[pl->n++], 32, "%s", g.gl_pathv[i]);
    globfree(&g);
#endif
}

/* «подпись» набора портов: меняется при подключении/отключении USB-переходника */
static void ports_signature(const portlist_t *pl, char *sig, size_t sz)
{
    sig[0] = '\0';
    for (int i = 0; i < pl->n; i++) {
        strncat(sig, pl->name[i], sz - strlen(sig) - 1);
        strncat(sig, ";",         sz - strlen(sig) - 1);
    }
}

/* ========================= состояние приложения ========================= */

typedef struct {
    GtkWidget *win;

    /* ---------------- нагрузка ET5410A+ ---------------- */
    et5410_t   et;
    const char *et_env;          /* ET5410_DEV или NULL -> автопоиск */
    char  et_portname[32];
    char  et_sig[512];           /* набор портов при последнем неудачном поиске */
    gint64 et_last_scan;
    int    et_miss;
    int    et_paused;            /* прибор отпущен в ручной режим */
    int    et_have;              /* есть свежий замер */
    char  et_abno[16];
    char et_fan[8];
    int fan_cnt;
    double let_v0;
    bool tran_on;
    gint64 off_end;
    GtkWidget *btn_vrange;
    bool scan; //— идёт ли поиск порога;
    double sc_start, sc_step;
    guint et_timer, rd_timer;

    GtkWidget *lbl_id, *lbl_v, *lbl_i, *lbl_p, *lbl_r;
    GtkWidget *lbl_status, *lbl_prot;
    GtkWidget *entry, *btn_input, *btn_sense, *btn_range, *btn_release;
    GtkWidget *e_vcut, *e_scount, *lbl_cap;
    double  ah, wh;
    gint64  cap_t;
    int mode;                    /* 0 CC, 1 CV, 2 CP, 3 CR */
    double ld_v, ld_i, ld_p, ld_r;

    /* нагрузочный тест */
    GtkWidget *e_i[LET_STEPS], *e_steptime;
    GtkWidget *btn_let_start, *btn_let_stop;
    int    let_state, let_n, let_idx;
    double let_cur[LET_STEPS];
    double let_time;
    gint64 let_t0;
    GtkWidget *e_short_t;
    gint64 short_armed, short_end;   /* моменты времени, мкс, как let_t0 */
    bool   short_on;
    double short_imax;
    char hosts[3][64];
    int n_hosts;

    /* ---------------- источник RD6018 ---------------- */
    rd6018_t   rd;
    int        rd_conn;
    const char *rd_env;
    char  rd_portname[64];
    char  rd_sig[512];
    gint64 rd_last_scan;
    int    rd_miss;
    int    rd_have;
    char rd_host[64];
    rd6018_status_t rs;
    GtkWidget     *rd_dd_hosts;      /* сам список */
    GtkStringList *rd_hosts_model;   /* строки для него */
    gint64 short_t0;

    GtkWidget *rd_lbl_id, *rd_lbl_v, *rd_lbl_i, *rd_lbl_p;
    GtkWidget *rd_lbl_mode, *rd_lbl_info, *rd_lbl_set, *rd_lbl_prot, *rd_lbl_status;
    GtkWidget *rd_e_v, *rd_e_i, *rd_e_ovp, *rd_e_ocp;
    GtkWidget *rd_btn_out;
    GtkWidget *lbl_scpi, *e_scpi;
    GtkWidget *e_ta, *e_tb, *e_wa, *e_wb;
    GtkWidget *btn_tran_start, *btn_tran_stop;
    GtkWidget *e_offdelay;
    GtkWidget *e_sc_start, *e_sc_step, *e_sc_end;
    GtkWidget *rd_e_host;

    /* ---------------- общее ---------------- */
    GtkWidget *lbl_eff;
    GtkWidget *tbl_win, *tbl_view;
    GPtrArray *tbl_rows;
    int        tbl_n;
} App;

/* ========================= вспомогательное ========================= */

static double let_cur_at(App *a, int idx)
{
    if(a->scan)
        return (a->sc_start+idx*a->sc_step);
    return a->let_cur[idx];
}

static void set_label(GtkWidget *l, const char *fmt, ...)
{
    char buf[160];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    gtk_label_set_text(GTK_LABEL(l), buf);
}

static double entry_num(GtkWidget *e)
{
    const char *t = gtk_editable_get_text(GTK_EDITABLE(e));
    char buf[64]; size_t j = 0;
    for (size_t i = 0; t[i] && j + 1 < sizeof buf; i++)
        buf[j++] = (t[i] == ',') ? '.' : t[i];   /* принимаем и запятую, и точку */
    buf[j] = '\0';
    return atof(buf);
}

static int entry_empty(GtkWidget *e)
{
    const char *t = gtk_editable_get_text(GTK_EDITABLE(e));
    while (*t == ' ') t++;
    return *t == '\0';
}

/* КПД, % — только когда оба прибора на связи и источник реально отдаёт мощность */
static int efficiency(App *a, double *eta)
{
    if (!a->et_have || !a->rd_have || !a->rs.output) return 0;
    if (a->rs.p_out < 0.05) return 0;
    *eta = 100.0 * a->ld_p / a->rs.p_out;
    return 1;
}

/* ========================= таблица замеров ========================= */

static void tbl_append(App *a, const char *note)
{
    if (!a->tbl_view) return;

    GDateTime *dt = g_date_time_new_now_local();
    char *tstr = g_date_time_format(dt, "%H:%M:%S");
    g_date_time_unref(dt);

    char ld[3][16], rs[3][16], ef[16];
    if (a->et_have) {
        snprintf(ld[0], 16, "%.3f", a->ld_v);
        snprintf(ld[1], 16, "%.3f", a->ld_i);
        snprintf(ld[2], 16, "%.2f", a->ld_p);
    } else for (int k = 0; k < 3; k++) snprintf(ld[k], 16, "-");
    if (a->rd_have) {
        snprintf(rs[0], 16, "%.2f", a->rs.v_out);
        snprintf(rs[1], 16, "%.2f", a->rs.i_out);
        snprintf(rs[2], 16, "%.2f", a->rs.p_out);
    } else for (int k = 0; k < 3; k++) snprintf(rs[k], 16, "-");
    double eta;
    if (efficiency(a, &eta)) snprintf(ef, sizeof ef, "%.1f", eta);
    else                     snprintf(ef, sizeof ef, "-");

    a->tbl_n++;
    char line[256];
    snprintf(line, sizeof line, "%3d  %-8s %7s %7s %7s %7s %7s %7s %6s  %s\n",
             a->tbl_n, tstr, ld[0], ld[1], ld[2], rs[0], rs[1], rs[2], ef, note ? note : "");

    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->tbl_view));
    GtkTextIter end; gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, line, -1);
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->tbl_view), &end, 0.0, FALSE, 0, 0);

    if (a->tbl_rows) {
        /* CSV: разделитель ';', десятичная точка; пустая ячейка, если прибора нет */
        #define CSVF(have, s) ((have) ? (s) : "")
        char *csv = g_strdup_printf("%d;%s;%s;%s;%s;%s;%s;%s;%s;%s",
                                    a->tbl_n, tstr,
                                    CSVF(a->et_have, ld[0]), CSVF(a->et_have, ld[1]), CSVF(a->et_have, ld[2]),
                                    CSVF(a->rd_have, rs[0]), CSVF(a->rd_have, rs[1]), CSVF(a->rd_have, rs[2]),
                                    strcmp(ef, "-") ? ef : "", note ? note : "");
        #undef CSVF
        g_ptr_array_add(a->tbl_rows, csv);
    }
    g_free(tstr);
}

/* ========================= подключение приборов ========================= */

/* Найти нагрузку. Порт, занятый источником, не трогаем. Поиск повторяется
 * сразу при изменении набора портов и не чаще раза в 5 с, если набор тот же. */
static int et_try_connect(App *a)
{
    gint64 t_now = g_get_monotonic_time();
    if (a->et_env) {
        if (t_now - a->et_last_scan < 2 * G_USEC_PER_SEC) return 0;
        a->et_last_scan = t_now;
        if (et5410_open(&a->et, a->et_env) == 0) {
            snprintf(a->et_portname, sizeof a->et_portname, "%s", a->et_env);
            return 1;
        }
        return 0;
    }

    portlist_t pl; list_ports(&pl);
    char sig[512]; ports_signature(&pl, sig, sizeof sig);
    if (!strcmp(sig, a->et_sig) && t_now - a->et_last_scan < RESCAN_US) return 0;
    a->et_last_scan = t_now;

    for (int i = 0; i < pl.n; i++) {
        if (a->rd_conn && !strcmp(pl.name[i], a->rd_portname)) continue;
        if (et5410_open(&a->et, pl.name[i]) == 0) {
            snprintf(a->et_portname, sizeof a->et_portname, "%s", pl.name[i]);
            a->et_sig[0] = '\0';
            return 1;
        }
    }
    snprintf(a->et_sig, sizeof a->et_sig, "%s", sig);
    return 0;
}

static int rd_try_connect(App *a)
{
    gint64 t_now = g_get_monotonic_time();
    if (a->rd_host[0] != '\0') {                              /* Wi-Fi */
        if (t_now - a->rd_last_scan < 2 * G_USEC_PER_SEC) return 0;
        a->rd_last_scan = t_now;
        if (rd6018_open_tcp(&a->rd, a->rd_host, 502, 1) == MB_OK) {
            snprintf(a->rd_portname, sizeof a->rd_portname, "%s", a->rd_host);
            return 1;
        }
        return 0;
    }
    if (a->rd_env) {
        if (t_now - a->rd_last_scan < 2 * G_USEC_PER_SEC) return 0;
        a->rd_last_scan = t_now;
        if (rd6018_open(&a->rd, a->rd_env, 115200, 1) == MB_OK) {
            snprintf(a->rd_portname, sizeof a->rd_portname, "%s", a->rd_env);
            return 1;
        }
        return 0;
    }

    portlist_t pl; list_ports(&pl);
    char sig[512]; ports_signature(&pl, sig, sizeof sig);
    if (!strcmp(sig, a->rd_sig) && t_now - a->rd_last_scan < RESCAN_US) return 0;
    a->rd_last_scan = t_now;

    for (int i = 0; i < pl.n; i++) {
        if (et5410_ok(&a->et) && !strcmp(pl.name[i], a->et_portname)) continue;
        if (rd6018_open(&a->rd, pl.name[i], 115200, 1) == MB_OK) {
            snprintf(a->rd_portname, sizeof a->rd_portname, "%s", pl.name[i]);
            a->rd_sig[0] = '\0';
            return 1;
        }
    }
    snprintf(a->rd_sig, sizeof a->rd_sig, "%s", sig);
    return 0;
}

/* после подключения нагрузки: шапка + синхронизация кнопки диапазона */
static void et_on_connected(App *a)
{
    char r[96];
    set_label(a->lbl_id, "%s   [%s]", a->et.idn, a->et_portname);
    if (et5410_cmd(&a->et, "LOAD:CRANge?", r, sizeof r, 400) > 0)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_range), strstr(r, "HIGH") != NULL);
    set_label(a->lbl_status, "Нагрузка подключена (%s)", a->et_portname);
}
static void hosts_save(App *a, const char *host);
static void rd_on_connected(App *a)
{
    if (a->rd_host[0] != '\0')
        hosts_save(a, a->rd_host);
    set_label(a->rd_lbl_id, "RD6018  SN %u  прошивка %d.%02d   [%s]",
              a->rd.serial, a->rd.fw / 100, a->rd.fw % 100, a->rd_portname);
    set_label(a->rd_lbl_status, "Источник подключён (%s)", a->rd_portname);
    double ovp, ocp;
    if (rd6018_read_ovp_ocp(&a->rd, &ovp, &ocp) == MB_OK) {
        char b[32];
        snprintf(b, sizeof b, "%.2f", ovp); gtk_editable_set_text(GTK_EDITABLE(a->rd_e_ovp), b);
        snprintf(b, sizeof b, "%.2f", ocp); gtk_editable_set_text(GTK_EDITABLE(a->rd_e_ocp), b);
    }
}

/* ========================= нагрузка: опрос + тест ========================= */

static void let_finish(App *a, const char *msg)
{
    a->let_state = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_input), FALSE); /* -> CH:SW OFF */
    gtk_widget_set_sensitive(a->btn_let_start, TRUE);
    set_label(a->lbl_status, "%s", msg);
}

static void update_eff(App *a)
{
    double eta;
    if (efficiency(a, &eta)) set_label(a->lbl_eff, "КПД (Pн / Pи): %.1f %%", eta);
    else                     set_label(a->lbl_eff, "КПД (Pн / Pи): —");
}
static int abno_latched(const char *s)
{
    const char *latched[] = { "OV", "OC", "OP", "OT", "LRV" };
    for (int k = 0; k < 5; k++)
        if (strcasecmp(s, latched[k]) == 0)
            return 1;
    return 0;
}
static int let_check(App *a, char *why, size_t n)    /* 0 — норма, 1 — стоп, причина в why */
{
    if(strcmp(a->et_abno, "UN") == 0)
    {
        snprintf(why, n, "%s", "Источник не отдаёт заданный ток.");
        return 1;
    }
    if (a->rd_have && !a->rs.output)
    {
        snprintf(why, n, "Выход Riden выключен");
        return 1;
    }
    if(strcasecmp(a->et_fan, "FAIL") == 0)
    {
        snprintf(why, n, "%s", "Вентилятор нагрузки неисправен.");
        return 1;
    }
    if (a->et_abno[0] != '\0' && strcmp(a->et_abno, "NONE") != 0)
    {
        snprintf(why, n, "Нагрузка: защита %s", a->et_abno);
        return 1;
    }
    if (a->let_v0 == 0)
    {
        double elapsed = (g_get_monotonic_time() - a->let_t0) / 1e6;
        if (elapsed > 2)
        {
            if (a->ld_v < 0.5)
            {
                snprintf(why, n, "Источник не подаёт напряжение");
                return 1;
            }
            a->let_v0 = a->ld_v;
        }
        return 0;
    }
    if (a->ld_v < 0.5 * a->let_v0)
    {
        snprintf(why, n, "Источник отключился: U=%.2f В при %.2f А.", a->ld_v, a->ld_i);
        return 1;
    }
    return 0;
}
static void et_sync_input_button(App *a, int on);
static bool et_send(App *a, const char *cmd);
static void short_stop(App *a, const char *why);
static gboolean et_poll_cb(gpointer data)
{
    App *a = data;
    char r[160];

    if (a->et_paused) return G_SOURCE_CONTINUE;

    if (!et5410_ok(&a->et)) {
        a->et_have = 0;
        if (et_try_connect(a)) { a->et_miss = 0; et_on_connected(a); }
        else { set_label(a->lbl_status, "Нагрузка не найдена — подключи прибор"); return G_SOURCE_CONTINUE; }
    }

    int got = et5410_cmd(&a->et, "MEAS:ALL?", r, sizeof r, 400);
    if (got > 0) {
        double i = 0, v = 0, p = 0, res = 0;
        const char *s = r;
        while (*s == 'R' || *s == ' ') s++;
        if (sscanf(s, "%lf %lf %lf %lf", &i, &v, &p, &res) >= 2) {
            a->et_miss = 0;
            a->et_have = 1;
            set_label(a->lbl_v, "%.3f V", v);
            set_label(a->lbl_i, "%.3f A", i);
            set_label(a->lbl_p, "%.2f W", p);
            set_label(a->lbl_r, "%.2f Ω", res);
            a->ld_v = v; a->ld_i = i; a->ld_p = p; a->ld_r = res;
            if(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_vrange)) && a->ld_v > 19)
            {
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_vrange), FALSE);
                set_label(a->lbl_status, "U выросло выше 19 В — переключено на высокий диапазон.");
            }
            gboolean input_on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_input));

            if (input_on) {                         /* отданная ёмкость */
                gint64 now = g_get_monotonic_time();
                if (a->cap_t == 0) a->cap_t = now;
                double dt = (now - a->cap_t) / 1e6; a->cap_t = now;
                if (dt > 0 && dt < 5) {
                    a->ah += i * dt / 3600.0;
                    a->wh += v * i * dt / 3600.0;
                }
                set_label(a->lbl_cap, "Отдано: %.4f А·ч | %.3f Вт·ч", a->ah, a->wh);
            }
            if (a->short_on)
            {
                if (a->ld_i > a->short_imax)
                    a->short_imax = a->ld_i;
                if (a->rd_have && !a->rs.output)
                    short_stop(a, "Выход блока питания выключен");
                else if (g_get_monotonic_time() - a->short_t0 > G_USEC_PER_SEC && a->ld_i < 0.05)
                    short_stop(a, "нет тока — источник отключился или в защите");
                else if (g_get_monotonic_time() >= a->short_end)
                    short_stop(a, "Завершён");
                else
                {
                    double left = (a->short_end - g_get_monotonic_time()) / 1e6;
                    set_label(a->lbl_status, "КЗ: осталось %.0f с, I = %.3f А", left, a->ld_i);
                }
            }
            /* защита АКБ от переразряда */
            double vpc = entry_num(a->e_vcut);
            double sc  = entry_num(a->e_scount); if (sc < 1) sc = 1;
            double vcut = vpc * sc;
            if (vcut > 0 && v > 0.05 && v <= vcut && input_on) {
                a->let_state = 0;
                gtk_widget_set_sensitive(a->btn_let_start, TRUE);
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_input), FALSE);
                set_label(a->lbl_status, "ОТСЕЧКА: U=%.3f В ≤ %.3f В (%.0fS) — вход выкл", v, vcut, sc);
            }
            update_eff(a);
        }
    } else if (got < 0 || ++a->et_miss >= 6) {      /* ошибка записи = порт пропал */
        et5410_close(&a->et);
        a->et_have = 0;
        a->et_sig[0] = '\0';                        /* искать заново сразу */
        set_label(a->lbl_status, "Нагрузка: связь потеряна — переподключение...");
        update_eff(a);
        return G_SOURCE_CONTINUE;
    }
    if (et5410_cmd(&a->et, "LOAD:ABNO?", r, sizeof r, 300) > 0)
    {
        const char *s = r; if (*s == 'R') s++;
        if(abno_latched(s))
            set_label(a->lbl_prot, "Защиты нагрузки: %s — выключи и включи нагрузку | Вентилятор: %s", (*s ? s : "—"), (a->et_fan[0] ? a->et_fan : "—"));
        else
            set_label(a->lbl_prot, "Защиты нагрузки: %s | Вентилятор: %s ", (*s ? s : "—"), (a->et_fan[0] ? a->et_fan : "—"));
        snprintf(a->et_abno, sizeof(a->et_abno), "%.15s",s);
    }
    a->fan_cnt ++;
    if(a->fan_cnt >= 10)
    {
        a->fan_cnt = 0;
        if(et5410_cmd(&a->et, "SELF:FAN?",r,sizeof r, 300)>0)
        {
            const char *s = r; if (*s == 'R') s++;
            snprintf(a->et_fan, sizeof a->et_fan, "%.7s", s);
        }
    }
    if (et5410_cmd(&a->et, "CH:SW?", r, sizeof r, 300) > 0)
    {
        const char *s = r; if (*s == 'R') s++;
        if (strcasecmp(s, "On") == 0)
            et_sync_input_button(a, 1);
        else if (strcasecmp(s, "Off") == 0)
            et_sync_input_button(a, 0);
        /* любой другой ответ — кнопку не трогаем */
    }
    if (a->off_end > 0)
    {
        double left = (a->off_end - g_get_monotonic_time())/1e6;
        if(left > 0)
            set_label(a->lbl_status, "Автовыкл через %.0f с", left);
        else
        {
            a->off_end = 0;
            set_label(a->lbl_status, "Автовыкл: время вышло, вход выключен");
        }
    }
    if(a->let_state)
    {
        char why[96];
        if(let_check(a,why, sizeof why))
        {
            double cur = 0, prev = 0;
            cur = let_cur_at(a, a->let_idx);
            prev = a->let_idx > 0 ? let_cur_at(a, a->let_idx - 1) : 0;
            if(a->scan)
                snprintf(why, sizeof why, "Порог между %.3f и %.3f А", prev, cur);
            tbl_append(a,why);
            let_finish(a,why);
        }
    }
    /* шаговый нагрузочный тест */
    if (a->let_state && a->let_time > 0) {
        double elapsed = (g_get_monotonic_time() - a->let_t0) / 1e6;

        if (elapsed >= a->let_time) {
            char note[64];
            snprintf(note, sizeof note, "тест: шаг %d, Iуст=%.3f A",
                     a->let_idx + 1, let_cur_at(a, a->let_idx));
            tbl_append(a, note);
            a->let_idx++;
            if (a->let_idx >= a->let_n) {
                if (a->scan)
                {
                    char msg[64];
                    snprintf(msg, sizeof msg, "Порог выше %.3f А", let_cur_at(a,a->let_n - 1));
                    tbl_append(a, msg);
                    let_finish(a, msg);
                }
                else
                    let_finish(a, "Тест завершён");
            } else {
                char c[48]; snprintf(c, sizeof c, "CURR:CC %.3f", let_cur_at(a, a->let_idx));
                et5410_ctrl(&a->et, c);
                a->let_t0 = g_get_monotonic_time();
                set_label(a->lbl_status, "Шаг %d/%d: %.3f A",
                          a->let_idx + 1, a->let_n, let_cur_at(a, a->let_idx));
            }
        } else {
            double left = a->let_time - elapsed;
            set_label(a->lbl_status, "Шаг %d/%d: %.3f A, осталось %.0f c",
                      a->let_idx + 1, a->let_n, let_cur_at(a, a->let_idx), left < 0 ? 0 : left);
        }
    }
    return G_SOURCE_CONTINUE;
}

/* ========================= Нагрузка: К/З тест ========================= */
static void on_short_clicked(GtkButton *b,  gpointer data)
{
        (void)b;
        App *a = data;
        if (a->short_on) { set_label(a->lbl_status, "КЗ уже идёт"); return; }
        if (a->ld_v < 0.5) { set_label(a->lbl_status, "Источник не подаёт напряжение"); return; }
        gint64 now = g_get_monotonic_time();
        if (a->et_paused) { set_label(a->lbl_status, "Нагрузка отпущена — сначала верни её ПК"); return; }
        /* 1. взвод */
        if (now > a->short_armed) {
            a->short_armed = now + 3 * G_USEC_PER_SEC;
            set_label(a->lbl_status, "Нажми ещё раз в течение 3 с для КЗ");
            return;
        }
        a->short_armed = 0;

        /* 2. проверки */
        if (!et5410_ok(&a->et)) { set_label(a->lbl_status, "Нагрузка не подключена"); return; }
        if (a->et_abno[0] != '\0' && strcasecmp(a->et_abno, "NONE") != 0) {
            set_label(a->lbl_status, "Защита %s — сначала перезапусти нагрузку", a->et_abno); return;
        }
        int t = (int)entry_num(a->e_short_t);
        if (t < 1 || t > 10) { set_label(a->lbl_status, "Время КЗ от 1 до 10 с"); return; }
        if(a->let_state)
        {
            set_label(a->lbl_status, "Нагрузка активна");
            return;
        }
        if(a->tran_on)
        {
            set_label(a->lbl_status, "Активен режим динамического теста.");
            return;
        }
        /* 3. запуск */
        char c[48];
        snprintf(c, sizeof c, "TIME:OFFDelay %d", t);
        if (!et_send(a, c) || !et_send(a, "CH:MODE SHOR") || !et_send(a, "CH:SW ON")) return;
        a->short_t0 = now;
        a->short_on   = true;
        a->short_imax = 0;
        a->short_end  = now + (gint64)t * G_USEC_PER_SEC;
        set_label(a->lbl_status, "КЗ-тест: %d с", t);
}
static void short_stop(App *a, const char *why)
{
    if(!a->short_on)
        return;
    a->short_on = false;

    et5410_ctrl(&a->et, "CH:SW OFF");
    et5410_ctrl(&a->et, "CH:MODE CC");
    et5410_ctrl(&a->et, "TIME:OFFDelay 0");
    et_sync_input_button(a, 0);
    char output[128];
    snprintf(output, sizeof output, "КЗ (%s): Iкз макс = %.3f А",why, a->short_imax);
    tbl_append(a,output);
    set_label(a->lbl_status,"КЗ (%s): Iкз макс = %.3f А",why, a->short_imax);
}
static void on_input_toggled(GtkToggleButton *t, gpointer data);
static void on_tran_stop(GtkButton *b, gpointer data);
static void et_sync_input_button(App *a, int on)
{
    GtkToggleButton *t = GTK_TOGGLE_BUTTON(a->btn_input);
    bool changed = gtk_toggle_button_get_active(t) != (gboolean)on;
    if (changed)
    {
        /* состояние сменили с передней панели — обновляем кнопку, не отправляя команду */
        g_signal_handlers_block_by_func(t, on_input_toggled, a);
        gtk_toggle_button_set_active(t, on);
        g_signal_handlers_unblock_by_func(t, on_input_toggled, a);
    }
    if (!on && changed)
    {
        a->off_end = 0;
        set_label(a->lbl_status, "Вход выключен");
        short_stop(a, "Вход выключен");
    }
    if (!on && a->tran_on)
        on_tran_stop(NULL, a);
    gtk_button_set_label(GTK_BUTTON(t), on ? "ВХОД: ON" : "ВХОД: OFF");
}

static void on_wifi_connect(GtkButton *b, gpointer data)
{
    (void) b;
    App* a = data;
    if(a->rd_conn)
        rd6018_close(&a->rd);
    a->rd_conn = 0;
    a->rd_have = 0;
    a->rd_last_scan = 0;
    a->rd_sig[0] = '\0';
    set_label(a->rd_lbl_status, "Переподключение...");
    snprintf(a->rd_host, sizeof a->rd_host, "%s", gtk_editable_get_text(GTK_EDITABLE(a->rd_e_host)));
    g_strstrip(a->rd_host);
}
static void on_rd_out_toggled(GtkToggleButton *t, gpointer data);

static void rd_sync_out_button(App *a, int on)
{
    GtkToggleButton *t = GTK_TOGGLE_BUTTON(a->rd_btn_out);
    if (gtk_toggle_button_get_active(t) != (gboolean)on) {
        /* состояние сменили с передней панели — обновляем кнопку, не отправляя команду */
        g_signal_handlers_block_by_func(t, on_rd_out_toggled, a);
        gtk_toggle_button_set_active(t, on);
        g_signal_handlers_unblock_by_func(t, on_rd_out_toggled, a);
    }
    gtk_button_set_label(GTK_BUTTON(t), on ? "ВЫХОД: ON" : "ВЫХОД: OFF");
}
/* ========================= источник: опрос ========================= */
static gboolean rd_poll_cb(gpointer data)
{
    App *a = data;

    if (!a->rd_conn) {
        a->rd_have = 0;
        if (rd_try_connect(a)) { a->rd_conn = 1; a->rd_miss = 0; rd_on_connected(a); }
        else { set_label(a->rd_lbl_status, "Источник не найден — подключи RD6018"); return G_SOURCE_CONTINUE; }
    }

    rd6018_status_t st;
    int err = rd6018_read_status(&a->rd, &st);
    if (err == MB_OK) {
        a->rd_miss = 0;
        a->rd_have = 1;
        a->rs = st;
        set_label(a->rd_lbl_v, "%.2f V", st.v_out);
        set_label(a->rd_lbl_i, "%.2f A", st.i_out);
        set_label(a->rd_lbl_p, "%.2f W", st.p_out);

        gtk_label_set_text(GTK_LABEL(a->rd_lbl_mode), st.output ? (st.cc ? "CC" : "CV") : "—");
        gtk_widget_remove_css_class(a->rd_lbl_mode, "cc");
        gtk_widget_remove_css_class(a->rd_lbl_mode, "cv");
        if (st.output) gtk_widget_add_css_class(a->rd_lbl_mode, st.cc ? "cc" : "cv");

        set_label(a->rd_lbl_set,  "Уставка: %.2f В / %.2f А", st.v_set, st.i_set);
        set_label(a->rd_lbl_info, "Вход: %.2f В   Температура: %.0f °C   Память: M%d",
                  st.v_in, st.temp_c, st.preset);
        set_label(a->rd_lbl_prot, "Защита источника: %s",
                  st.protect == 1 ? "OVP сработала!" : st.protect == 2 ? "OCP сработала!" : "нет");
        rd_sync_out_button(a, st.output);
        update_eff(a);
    } else if (err == MB_ERR_IO || ++a->rd_miss >= 8) {   /* порт пропал или ~2 с без ответа */
        rd6018_close(&a->rd);
        a->rd_conn = 0;
        a->rd_have = 0;
        a->rd_sig[0] = '\0';
        set_label(a->rd_lbl_status, "Источник: связь потеряна — переподключение...");
        update_eff(a);
    }
    return G_SOURCE_CONTINUE;
}

/* ========================= колбэки нагрузки ========================= */

static void set_mode(App *a, int m, const char *name)
{
    a->mode = m;
    char c[32];
    snprintf(c, sizeof c, "CH:MODE %s", name);
    et5410_ctrl(&a->et, c);
    et5410_ctrl(&a->et, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_range))
                        ? "LOAD:CRANge HIGH" : "LOAD:CRANge LOW");
    const char *hint = (m == 0) ? "уставка тока, A"
                     : (m == 1) ? "уставка напряжения, V"
                     : (m == 2) ? "уставка мощности, W"
                     :            "уставка сопротивления, Ω";
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->entry), hint);
}
static void on_mode_cc(GtkButton *b, gpointer d) { (void)b; set_mode(d, 0, "CC"); }
static void on_mode_cv(GtkButton *b, gpointer d) { (void)b; set_mode(d, 1, "CV"); }
static void on_mode_cp(GtkButton *b, gpointer d) { (void)b; set_mode(d, 2, "CP"); }
static void on_mode_cr(GtkButton *b, gpointer d) { (void)b; set_mode(d, 3, "CR"); }

static void on_set_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    double val = entry_num(a->entry);
    const char *verb = (a->mode == 0) ? "CURR:CC"
                     : (a->mode == 1) ? "VOLT:CV"
                     : (a->mode == 2) ? "POWE:CP"
                     :                  "RESI:CR";
    if (a->mode == 0)
        et5410_ctrl(&a->et, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_range))
                            ? "LOAD:CRANge HIGH" : "LOAD:CRANge LOW");
    char c[48];
    snprintf(c, sizeof c, "%s %.3f", verb, val);
    if (et5410_ctrl(&a->et, c)) set_label(a->lbl_status, "Задано: %s", c);
    else                        set_label(a->lbl_status, "Прибор отклонил: %s — проверь диапазон и сброс защиты OC", c);
}

static void on_input_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    char c[48];
    gboolean on = gtk_toggle_button_get_active(t);
    if(on)
    {
        double vpc = entry_num(a->e_vcut);
        double sc  = entry_num(a->e_scount);
        if (sc < 1)
            sc = 1;
        double vcut = vpc * sc;
        et5410_ctrl(&a->et, "VOLT:OFF 0.1");
        if(vcut > 0)
        {
            double hw_off = vcut - 0.1 * sc;
            double hw_on = vcut + 0.3 * sc;
            snprintf(c, sizeof c, "VOLT:ON %.2f",  hw_on);
            et5410_ctrl(&a->et, c);
            snprintf(c, sizeof c, "VOLT:OFF %.2f", hw_off);
            et5410_ctrl(&a->et, c);
        }
        else
            et5410_ctrl(&a->et, "VOLT:ON 0.1");
        int t = (int)entry_num(a->e_offdelay);
        if (t < 0)
            t = 0;
        if (t > 60000)
            t = 60000;
        if(t > 0)
        {
            a->off_end = g_get_monotonic_time() + (gint64)t * 1000000;
            set_label(a->lbl_status, "Вход выключится через %d с", t);
        }
        else
        {
            a->off_end = 0;
            set_label(a->lbl_status, "");
        }
        snprintf(c, sizeof c, "TIME:OFFDelay %d",t);
        et5410_ctrl(&a->et, c);
    }
    et5410_ctrl(&a->et, on ? "CH:SW ON" : "CH:SW OFF");
    gtk_button_set_label(GTK_BUTTON(t), on ? "ВХОД: ON" : "ВХОД: OFF");
    if(!on)
        short_stop(a, "вход выключен");
    if (on)
    {
        a->ah = 0; a->wh = 0;
        a->cap_t = g_get_monotonic_time();
        set_label(a->lbl_cap, "Отдано: 0.0000 А·ч | 0.000 Вт·ч");
    } else
    {
        a->cap_t = 0;
    }
    if(a->tran_on)
    {
        on_tran_stop(NULL, a);
        return;
    }
}

static void on_sense_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    gboolean on = gtk_toggle_button_get_active(t);
    et5410_ctrl(&a->et, on ? "LOAD:Sense ON" : "LOAD:Sense OFF");
    gtk_button_set_label(GTK_BUTTON(t), on ? "Sense: ВКЛ (прибор)" : "Sense: выкл");
}
static void on_vrange_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    gboolean low = gtk_toggle_button_get_active(t);
    if(low && a->ld_v > 19.5f)
    {
        g_signal_handlers_block_by_func(t, on_vrange_toggled, a);
        gtk_toggle_button_set_active(t, FALSE);
        g_signal_handlers_unblock_by_func(t, on_vrange_toggled, a);
        set_label(a->lbl_status, "U = %.1f В > 20 В — точный диапазон недоступен", a->ld_v);
        return;
    }
    et5410_ctrl(&a->et, low ? "LOAD:VRANge LOW" : "LOAD:VRANge HIGH");
    gtk_button_set_label(GTK_BUTTON(t), low ? "Диапазон напряжения: точный (до 20 В)"
                                             : "Диапазон напряжения: высокий (до 150 В)");
}

static void on_range_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    gboolean high = gtk_toggle_button_get_active(t);
    et5410_ctrl(&a->et, high ? "LOAD:CRANge HIGH" : "LOAD:CRANge LOW");
    gtk_button_set_label(GTK_BUTTON(t), high ? "Диапазон тока: грубый (до 40 A)"
                                             : "Диапазон тока: точный (до 3 A)");
}
static void on_release_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    gboolean rel = gtk_toggle_button_get_active(t);
    if (rel) {
        if (et5410_ok(&a->et)) {
            a->let_state = 0;
            gtk_widget_set_sensitive(a->btn_let_start, TRUE);
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_input)))
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_input), FALSE);
            char r[48];
            et5410_cmd(&a->et, "SYST:LOCA", r, sizeof r, 300);
        }
        a->et_paused = 1;
        a->et_have = 0;
        gtk_button_set_label(GTK_BUTTON(t), "Нагрузка отпущена — вернуть ПК");
        set_label(a->lbl_status, "Нагрузка в ручном режиме. Можно отключать от ПК");
    } else {
        a->et_paused = 0;
        if (et5410_ok(&a->et)) et5410_close(&a->et);
        a->et_sig[0] = '\0';
        a->et_miss = 0;
        gtk_button_set_label(GTK_BUTTON(t), "Отпустить нагрузку (ручной режим)");
        if(a->tran_on)
            on_tran_stop(NULL,a );
        set_label(a->lbl_status, "Управление нагрузкой возвращено ПК");
    }
}

/* ========================= колбэки источника ========================= */

static void on_rd_set(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->rd_conn) { set_label(a->rd_lbl_status, "Источник не подключён"); return; }
    if(et5410_ok(&a->et))
    {
        if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_vrange))
            && !entry_empty(a->rd_e_v) && entry_num(a->rd_e_v) > 19)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_vrange), FALSE);
    }
    int err = MB_OK;
    if (!entry_empty(a->rd_e_v)) err = rd6018_set_voltage(&a->rd, entry_num(a->rd_e_v));
    if (err == MB_OK && !entry_empty(a->rd_e_i)) err = rd6018_set_current(&a->rd, entry_num(a->rd_e_i));

    if (err == MB_OK) set_label(a->rd_lbl_status, "Уставка источника задана");
    else if (err == MB_ERR_ARG)
        set_label(a->rd_lbl_status, "Вне диапазона: 0…%.2f В, 0…%.2f А", RD6018_VMAX, RD6018_IMAX);
    else set_label(a->rd_lbl_status, "Ошибка: %s", rd6018_strerror(err));
}

static void on_rd_prot(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->rd_conn) { set_label(a->rd_lbl_status, "Источник не подключён"); return; }

    int err = MB_OK;
    if (!entry_empty(a->rd_e_ovp)) err = rd6018_set_ovp(&a->rd, entry_num(a->rd_e_ovp));
    if (err == MB_OK && !entry_empty(a->rd_e_ocp)) err = rd6018_set_ocp(&a->rd, entry_num(a->rd_e_ocp));

    if (err == MB_OK) set_label(a->rd_lbl_status, "Пороги OVP/OCP заданы");
    else set_label(a->rd_lbl_status, "Ошибка: %s", rd6018_strerror(err));
}

static void on_rd_out_toggled(GtkToggleButton *t, gpointer data)
{
    App *a = data;
    gboolean on = gtk_toggle_button_get_active(t);
    if (!a->rd_conn) {
        set_label(a->rd_lbl_status, "Источник не подключён");
        rd_sync_out_button(a, 0);
        return;
    }
    int err = rd6018_output(&a->rd, on);
    if (err) set_label(a->rd_lbl_status, "Ошибка: %s", rd6018_strerror(err));
    gtk_button_set_label(GTK_BUTTON(t), on ? "ВЫХОД: ON" : "ВЫХОД: OFF");
}

/* ========================= таблица: окно и кнопки ========================= */

static void on_tbl_snap(GtkButton *b, gpointer data) { (void)b; tbl_append((App*)data, "ручной снимок"); }

static void on_tbl_clear(GtkButton *b, gpointer data)
{
    App *a = data; (void)b;
    if (a->tbl_rows) g_ptr_array_set_size(a->tbl_rows, 0);
    a->tbl_n = 0;
    if (a->tbl_view) {
        GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->tbl_view));
        gtk_text_buffer_set_text(buf, TBL_HEADER, -1);
    }
}

static void on_tbl_export(GtkButton *b, gpointer data)
{
    App *a = data; (void)b;
    if (!a->tbl_rows || a->tbl_rows->len == 0) {
        set_label(a->lbl_status, "Таблица пуста — нечего экспортировать");
        return;
    }
    GDateTime *dt = g_date_time_new_now_local();
    char *stamp = g_date_time_format(dt, "%Y%m%d_%H%M%S");
    g_date_time_unref(dt);
    char *name = g_strdup_printf("bench_log_%s.csv", stamp);
    char *path = g_build_filename(g_get_home_dir(), name, NULL);
    FILE *fp = fopen(path, "w");
    if (fp) {
        fprintf(fp, "N;time;U_load_V;I_load_A;P_load_W;U_src_V;I_src_A;P_src_W;eff_pct;note\n");
        for (guint k = 0; k < a->tbl_rows->len; k++)
            fprintf(fp, "%s\n", (const char*)g_ptr_array_index(a->tbl_rows, k));
        fclose(fp);
        set_label(a->lbl_status, "CSV сохранён: %s", path);
    } else {
        set_label(a->lbl_status, "Не удалось записать CSV: %s", path);
    }
    g_free(stamp); g_free(name); g_free(path);
}

static gboolean on_tbl_close(GtkWindow *w, gpointer data)
{
    (void)data;
    gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
    return TRUE;
}

static void build_table_window(App *a)
{
    a->tbl_win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(a->tbl_win), "Стенд — таблица замеров");
    gtk_window_set_default_size(GTK_WINDOW(a->tbl_win), 820, 440);
    gtk_window_set_transient_for(GTK_WINDOW(a->tbl_win), GTK_WINDOW(a->win));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(a->tbl_win), TRUE);
    g_signal_connect(a->tbl_win, "close-request", G_CALLBACK(on_tbl_close), a);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(box, 8);  gtk_widget_set_margin_bottom(box, 8);
    gtk_widget_set_margin_start(box, 8); gtk_widget_set_margin_end(box, 8);
    gtk_window_set_child(GTK_WINDOW(a->tbl_win), box);

    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    a->tbl_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(a->tbl_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(a->tbl_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(a->tbl_view), TRUE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->tbl_view)), TBL_HEADER, -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), a->tbl_view);
    gtk_box_append(GTK_BOX(box), sw);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bsnap  = gtk_button_new_with_label("Снять строку");
    GtkWidget *bclear = gtk_button_new_with_label("Очистить");
    GtkWidget *bexp   = gtk_button_new_with_label("Экспорт CSV");
    g_signal_connect(bsnap,  "clicked", G_CALLBACK(on_tbl_snap),   a);
    g_signal_connect(bclear, "clicked", G_CALLBACK(on_tbl_clear),  a);
    g_signal_connect(bexp,   "clicked", G_CALLBACK(on_tbl_export), a);
    gtk_widget_set_hexpand(bsnap, TRUE); gtk_widget_set_hexpand(bclear, TRUE); gtk_widget_set_hexpand(bexp, TRUE);
    gtk_box_append(GTK_BOX(bar), bsnap);
    gtk_box_append(GTK_BOX(bar), bclear);
    gtk_box_append(GTK_BOX(bar), bexp);
    gtk_box_append(GTK_BOX(box), bar);
}

static void on_toggle_table(GtkButton *b, gpointer data)
{
    App *a = data; (void)b;
    if (!a->tbl_win) build_table_window(a);
    if (gtk_widget_get_visible(a->tbl_win)) gtk_widget_set_visible(a->tbl_win, FALSE);
    else                                    gtk_window_present(GTK_WINDOW(a->tbl_win));
}
static void let_begin(App *a, double t);
static void on_scan_start(GtkButton *b, gpointer data);
/* ========================= нагрузочный тест ========================= */
static void on_let_start(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!et5410_ok(&a->et)) { set_label(a->lbl_status, "Нагрузка не подключена"); return; }
    if (a->et_paused) { set_label(a->lbl_status, "Нагрузка отпущена — сначала верни её ПК"); return; }
    if (a->et_abno[0] != '\0' && strcmp(a->et_abno, "NONE") != 0)
    {
        set_label(a->lbl_status, "Защита нагрузки сработала ранее (%s) — перезапусти ET5410", a->et_abno);
        return;
    }
    if (a->tran_on)
    {
        set_label(a->lbl_status, "Идёт динамика -- сначала СТОП");
        return;
    }
    double t = entry_num(a->e_steptime);
    a->let_n = 0;
    for (int k = 0; k < LET_STEPS; k++) {
        double c = entry_num(a->e_i[k]);
        if (c > LOAD_IMAX) { set_label(a->lbl_status, "Ток %d > %.0f A (предел)", k + 1, LOAD_IMAX); return; }
        if (c > 0) a->let_cur[a->let_n++] = c;      /* пустое / 0 — шаг пропускаем */
    }
    if (a->let_n == 0) { set_label(a->lbl_status, "Задай хотя бы один ток > 0"); return; }
    if (t < 0)         { set_label(a->lbl_status, "Время не может быть отрицательным"); return; }
    a->scan = false;
    let_begin(a, t);
}
static void on_scan_start(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;

    if (!et5410_ok(&a->et)) { set_label(a->lbl_status, "Нагрузка не подключена"); return; }
    if (a->et_paused) { set_label(a->lbl_status, "Нагрузка отпущена — сначала верни её ПК"); return; }
    if (a->et_abno[0] != '\0' && strcmp(a->et_abno, "NONE") != 0)
    {
        set_label(a->lbl_status, "Защита нагрузки сработала ранее (%s) — перезапусти ET5410", a->et_abno);
        return;
    }
    if (a->tran_on)
    {
        set_label(a->lbl_status, "Идёт динамика -- сначала СТОП");
        return;
    }
    if (a->let_state)
    {
        set_label(a->lbl_status, "Идёт тест");
        return;
    }

    /* 2. прочитать поля */
    double start = entry_num(a->e_sc_start);
    double step  = entry_num(a->e_sc_step);
    double end   = entry_num(a->e_sc_end);
    double t     = entry_num(a->e_steptime);

    if (start <= 0)
    {
        set_label(a->lbl_status, "Старт должен быть > 0");
        return;
    }
    if (step <= 0)
    {
        set_label(a->lbl_status, "Шаг должен быть > 0");
        return;
    }
    if(end <= start)
    {
        set_label(a->lbl_status, "Стоп должен быть больше старта");
        return;
    }
    if (end > LOAD_IMAX)
    {
        set_label(a->lbl_status, "Предел по максимальному току, %.0f", LOAD_IMAX);
        return;
    }
    if(t < 3)
    {
        set_label(a->lbl_status, "Время шага должно быть не меньше 3 с");
        return;
    }
    if(end * a->ld_v > 400)
    {
            set_label(a->lbl_status, "Установленная мощность %.0f больше, чем 400 W.", end * a->ld_v);
            return;
    }

    /* 4. запомнить и посчитать число ступеней */
    a->sc_start = start;
    a->sc_step  = step;
    a->let_n = (int)((end - start) / step + 1e-6) + 1;

    /* 5. запуск */
    a->scan = true;
    let_begin(a, t);
}
static void let_begin(App *a, double t)
{
    if (a->ld_v < 0.5)
    {
        set_label(a->lbl_status, "Источник не подаёт напряжение");
        a->scan = false;
        return;
    }
    a->let_time = t; a->let_idx = 0; a->let_state = 1;
    a->let_v0 = 0;
    set_mode(a, 0, "CC");

    /* токи > 3 А — только в грубом диапазоне; ставим после смены режима */
    double imax = 0;
    for (int k = 0; k < a->let_n; k++) if (let_cur_at(a, k) > imax) imax = let_cur_at(a, k);
    if (imax > 3.0) {
        if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->btn_range)))
            et5410_ctrl(&a->et, "LOAD:CRANge HIGH");
        else
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_range), TRUE);
    }
    char c[48]; snprintf(c, sizeof c, "CURR:CC %.3f", let_cur_at(a, 0));
    et5410_ctrl(&a->et, c);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->btn_input), TRUE);   /* -> CH:SW ON */
    a->let_t0 = g_get_monotonic_time();
    gtk_widget_set_sensitive(a->btn_let_start, FALSE);
    if (t > 0) set_label(a->lbl_status, "Шаг 1/%d: %.3f A, %.0f c/шаг", a->let_n, let_cur_at(a, 0), t);
    else       set_label(a->lbl_status, "Ток %.3f A (время 0 = бесконечно, жми «Стоп»)", let_cur_at(a, 0));
}

static void on_let_stop(GtkButton *b, gpointer data) { (void)b; let_finish((App*)data, "Остановлено"); }

/* ========================= окно ========================= */

static GtkWidget *readout(void)
{
    GtkWidget *l = gtk_label_new("—");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_add_css_class(l, "readout");
    return l;
}

static GtkWidget *num_entry(const char *ph)
{
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), ph);
    return e;
}

static GtkWidget *left_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

static GtkWidget *new_grid(void)
{
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    gtk_grid_set_column_spacing(GTK_GRID(g), 12);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE);
    gtk_widget_set_margin_top(g, 10); gtk_widget_set_margin_bottom(g, 10);
    gtk_widget_set_margin_start(g, 10); gtk_widget_set_margin_end(g, 10);
    return g;
}
static void on_scpi_send(GtkButton *b, gpointer data)
{
    App * a = data;
    (void)b;
    int error = 0;
    const char * cmd = gtk_editable_get_text(GTK_EDITABLE(a->e_scpi));
    char r[160];
    size_t n = strlen(cmd);
    if (n==0)
        return;
    if(cmd[n-1] == '?')
    {
        int got = et5410_cmd(&a->et, cmd, r, sizeof r, 300);
        const char * s = r;
        if (got > 0)
        {
            if (*s == 'R') s++;
            set_label(a->lbl_scpi, "Ответ: %s",s);
        }
        else
            set_label(a->lbl_scpi, "Ответ: нет ответа");
    }
    else
    {
        error = et5410_ctrl(&a->et,cmd);
        set_label(a->lbl_scpi, "Ответ: %s", error ? "OK" : "ошибка");
    }

}
/* панель нагрузки (левая колонка) */
static bool et_send(App *a, const char *cmd)
{
    if(!et5410_ctrl(&a->et,cmd))
    {
        set_label(a->lbl_status, "Прибор отклонил: %s", cmd);
        return false;
    }
    return true;
}
static void on_tran_start(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    //g_print("Start\n");
    char c[48];
    double currentA = entry_num(a->e_ta);
    double currentB = entry_num(a->e_tb);
    int timeA = (int) entry_num(a->e_wa);
    int timeB = (int) entry_num(a->e_wb);
    if (a->et_paused) { set_label(a->lbl_status, "Нагрузка отпущена — сначала верни её ПК"); return; }
    if(!et5410_ok(&a->et))
    {
        set_label(a->lbl_status, "Нагрузка не подключенна");
        return;
    }
    if(a->let_state)
    {
        set_label(a->lbl_status, "Идёт нагрузочный тест");
        return;
    }
    if(currentA <= 0 || currentB <= 0 || currentA > LOAD_IMAX || currentB > LOAD_IMAX)
    {
        set_label(a->lbl_status, "Токи от 0 до 40 А");
        return;
    }
    if (timeA < TRAN_TMIN_MS || timeB < TRAN_TMIN_MS || timeA > TRAN_TMAX_MS || timeB > TRAN_TMAX_MS)
    {
        set_label(a->lbl_status, "Время от 50 до 60000 мс");
        return;
    }
    double imax = currentA > currentB ? currentA : currentB;
    if(imax * a->ld_v > 400)
    {
        set_label(a->lbl_status, "Мощность %.0f > 400 Вт.", imax * a->ld_v);
        return;
    }
    //set_label(a->lbl_status, "Проверки пройдены");
    if(imax > 3)
    {
        if(!et_send(a, "LOAD:CRANge HIGH"))
            return;
    }
    else
    {
        if(!et_send(a, "LOAD:CRANge LOW"))
            return;
    }
    if(!et_send(a, "CH:MODE TRAN")) return;
    if(!et_send(a, "TRAN:STATe CC")) return;
    if(!et_send(a, "TRAN:MODE COUT")) return;
    snprintf(c, sizeof c, "CURR:TA %.3f", currentA);
    if(!et_send(a, c))
        return;
    snprintf(c, sizeof c, "CURR:TB %.3f", currentB);
    if(!et_send(a, c))
        return;
    snprintf(c, sizeof c, "TIME:WA %d", timeA);
    if(!et_send(a, c))
        return;
    snprintf(c, sizeof c, "TIME:WB %d", timeB);
    if(!et_send(a, c))
        return;
    if(!et_send(a,"CH:SW ON"))
    {
        et_sync_input_button(a, 1);
        return;
    }
    a->tran_on = true;
    set_label(a->lbl_status, "Динамика: %.3f ↔ %.3f А, %d/%d мс", currentA, currentB, timeA, timeB);

}
static void on_tran_stop(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    et_send(a, "CH:SW OFF");
    et_send(a, "CH:MODE CC");
    a->tran_on = false;
    et_sync_input_button(a, 0);
    set_label(a->lbl_status, "Динамика остановлена");
}
static GtkWidget *build_load_panel(App *a)
{
    GtkWidget *grid = new_grid();
    int row = 0;

    a->lbl_id = left_label("Нагрузка: поиск...");
    gtk_label_set_ellipsize(GTK_LABEL(a->lbl_id), PANGO_ELLIPSIZE_END);
    gtk_grid_attach(GTK_GRID(grid), a->lbl_id, 0, row++, 4, 1);

    a->lbl_v = readout(); a->lbl_i = readout(); a->lbl_p = readout(); a->lbl_r = readout();
    gtk_grid_attach(GTK_GRID(grid), a->lbl_v, 0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->lbl_i, 2, row++, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->lbl_p, 0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->lbl_r, 2, row++, 2, 1);

    const char *names[4] = { "CC", "CV", "CP", "CR" };
    GCallback cbs[4] = { G_CALLBACK(on_mode_cc), G_CALLBACK(on_mode_cv),
                         G_CALLBACK(on_mode_cp), G_CALLBACK(on_mode_cr) };
    for (int k = 0; k < 4; k++) {
        GtkWidget *bm = gtk_button_new_with_label(names[k]);
        g_signal_connect(bm, "clicked", cbs[k], a);
        gtk_grid_attach(GTK_GRID(grid), bm, k, row, 1, 1);
    }
    row++;

    a->entry = num_entry("уставка (A для CC / V для CV)");
    GtkWidget *bset = gtk_button_new_with_label("Задать");
    g_signal_connect(bset, "clicked", G_CALLBACK(on_set_clicked), a);
    gtk_grid_attach(GTK_GRID(grid), a->entry, 0, row,   3, 1);
    gtk_grid_attach(GTK_GRID(grid), bset,     3, row++, 1, 1);

    a->btn_input = gtk_toggle_button_new_with_label("ВХОД: OFF");
    g_signal_connect(a->btn_input, "toggled", G_CALLBACK(on_input_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_input, 0, row++, 4, 1);

    gtk_grid_attach(GTK_GRID(grid), left_label("Отсечка АКБ: В/банка × банок S (0 = выкл):"), 0, row++, 4, 1);
    a->e_vcut   = num_entry("В/банка");
    a->e_scount = num_entry("банок S (пусто=1)");
    gtk_grid_attach(GTK_GRID(grid), a->e_vcut,   0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_scount, 2, row++, 2, 1);

    a->e_offdelay = num_entry("Автовыкл, с (0 = нет)");
    gtk_grid_attach(GTK_GRID(grid), a->e_offdelay, 0, row++, 4, 1);

    a->lbl_cap = left_label("Отдано: 0.0000 А·ч | 0.000 Вт·ч");
    gtk_grid_attach(GTK_GRID(grid), a->lbl_cap, 0, row++, 4, 1);

    a->btn_vrange = gtk_toggle_button_new_with_label("Диапазон U: высокий (до 150 В)");
    g_signal_connect(a->btn_vrange, "toggled", G_CALLBACK(on_vrange_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_vrange, 0, row++, 4, 1);

    a->btn_sense = gtk_toggle_button_new_with_label("Sense: выкл");
    g_signal_connect(a->btn_sense, "toggled", G_CALLBACK(on_sense_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_sense, 0, row,   2, 1);

    a->btn_range = gtk_toggle_button_new_with_label("Диапазон тока: точный (до 3 A)");
    g_signal_connect(a->btn_range, "toggled", G_CALLBACK(on_range_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_range, 2, row++, 2, 1);

    a->btn_release = gtk_toggle_button_new_with_label("Отпустить нагрузку (ручной режим)");
    g_signal_connect(a->btn_release, "toggled", G_CALLBACK(on_release_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_release, 0, row++, 4, 1);

    a->lbl_prot = left_label("Защиты нагрузки: —");
    gtk_grid_attach(GTK_GRID(grid), a->lbl_prot, 0, row++, 4, 1);

    a->e_ta = num_entry("I A, A");
    a->e_tb = num_entry("I B, A");
    a->e_wa = num_entry("t A, мс");
    a->e_wb = num_entry("t B, мс");
    a->btn_tran_start = gtk_button_new_with_label("Старт динамики");
    a->btn_tran_stop  = gtk_button_new_with_label("Стоп динамики");

    a->e_short_t = num_entry("КЗ, с (1–10)");
    GtkWidget *bshort = gtk_button_new_with_label("КЗ-тест");
    g_signal_connect(bshort, "clicked", G_CALLBACK(on_short_clicked), a);
    gtk_grid_attach(GTK_GRID(grid), a->e_short_t, 0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), bshort,       2, row++, 2, 1);

    gtk_grid_attach(GTK_GRID(grid), a->e_ta, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_tb, 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_wa, 2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_wb, 3, row++, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), a->btn_tran_start, 0, row++, 4, 1);
    gtk_grid_attach(GTK_GRID(grid), a->btn_tran_stop,  0, row++, 4, 1);

    g_signal_connect(a->btn_tran_start, "clicked",G_CALLBACK(on_tran_start),a);
    g_signal_connect(a->btn_tran_stop,  "clicked", G_CALLBACK(on_tran_stop),a);

    if(getenv("ET5410_SCPI"))
    {
        a->e_scpi = num_entry("SCPI, напр. LOAD:ABNO?");                 /* поле ввода → сохранили */
        GtkWidget *bscpi = gtk_button_new_with_label("Отправить");      /* кнопка → локальная переменная */
        g_signal_connect(bscpi, "clicked", G_CALLBACK(on_scpi_send), a); /* клик → функция on_scpi_send */
        gtk_grid_attach(GTK_GRID(grid), a->e_scpi, 0, row,   2, 1);
        gtk_grid_attach(GTK_GRID(grid), bscpi,     2, row++, 1, 1);
        a->lbl_scpi = left_label("Ответ: —");
        gtk_grid_attach(GTK_GRID(grid), a->lbl_scpi, 0, row++, 4, 1);
    }
    a->lbl_status = left_label("Готов");
    gtk_label_set_wrap(GTK_LABEL(a->lbl_status), TRUE);
    gtk_grid_attach(GTK_GRID(grid), a->lbl_status, 0, row++, 4, 1);

    GtkWidget *frame = gtk_frame_new("Нагрузка ET5410A+");
    gtk_frame_set_child(GTK_FRAME(frame), grid);

    return frame;
}

/* панель источника (правая колонка) */
static void hosts_fill_dd(App *a)
{
    const char* arr[4];
    for (int i = 0; i < a->n_hosts; i++)
        arr[i]=a->hosts[i];
    arr[a->n_hosts] = NULL;
    guint old = g_list_model_get_n_items(G_LIST_MODEL(a->rd_hosts_model));
    gtk_string_list_splice(a->rd_hosts_model, 0, old, arr);
    if (a->n_hosts > 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->rd_dd_hosts), 0);
}
static void on_host_selected(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)pspec;
    App *a = data;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
    if(i == GTK_INVALID_LIST_POSITION || i >= (guint)a->n_hosts)
        return;
    gtk_editable_set_text(GTK_EDITABLE(a->rd_e_host), a->hosts[i]);
}
static GtkWidget *build_rd_panel(App *a)
{
    GtkWidget *grid = new_grid();
    int row = 0;

    a->rd_lbl_id = left_label("Источник: поиск...");
    gtk_label_set_ellipsize(GTK_LABEL(a->rd_lbl_id), PANGO_ELLIPSIZE_END);
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_id, 0, row++, 4, 1);

    a->rd_e_host = num_entry("Хост Wi-Fi (пусто = USB)");
    a->rd_hosts_model = gtk_string_list_new(NULL);
    a->rd_dd_hosts = gtk_drop_down_new(G_LIST_MODEL(a->rd_hosts_model), NULL);
    g_signal_connect(a->rd_dd_hosts, "notify::selected", G_CALLBACK(on_host_selected), a);
    GtkWidget *bconn = gtk_button_new_with_label("Подключить");
    g_signal_connect(bconn, "clicked", G_CALLBACK(on_wifi_connect), a);
    gtk_grid_attach(GTK_GRID(grid), a->rd_e_host,   0, row,   3, 1);   /* поле: колонки 0–2 */
    gtk_grid_attach(GTK_GRID(grid), bconn,          3, row++, 1, 1);   /* кнопка: колонка 3, конец строки */
    gtk_grid_attach(GTK_GRID(grid), a->rd_dd_hosts, 0, row++, 4, 1);   /* список: своя строка */

    a->rd_lbl_v = readout(); a->rd_lbl_i = readout(); a->rd_lbl_p = readout();
    a->rd_lbl_mode = readout();
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_v,    0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_i,    2, row++, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_p,    0, row,   2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_mode, 2, row++, 2, 1);

    a->rd_lbl_set = left_label("Уставка: —");
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_set, 0, row++, 4, 1);

    a->rd_e_v = num_entry("U, В");
    a->rd_e_i = num_entry("I, А");
    GtkWidget *bset = gtk_button_new_with_label("Задать");
    g_signal_connect(bset, "clicked", G_CALLBACK(on_rd_set), a);
    g_signal_connect_swapped(a->rd_e_v, "activate", G_CALLBACK(gtk_widget_activate), bset);
    g_signal_connect_swapped(a->rd_e_i, "activate", G_CALLBACK(gtk_widget_activate), bset);
    gtk_grid_attach(GTK_GRID(grid), a->rd_e_v, 0, row, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->rd_e_i, 2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), bset,      3, row++, 1, 1);

    a->rd_btn_out = gtk_toggle_button_new_with_label("ВЫХОД: OFF");
    g_signal_connect(a->rd_btn_out, "toggled", G_CALLBACK(on_rd_out_toggled), a);
    gtk_grid_attach(GTK_GRID(grid), a->rd_btn_out, 0, row++, 4, 1);

    gtk_grid_attach(GTK_GRID(grid), left_label("Пороги защиты:"), 0, row++, 4, 1);
    a->rd_e_ovp = num_entry("OVP, В");
    a->rd_e_ocp = num_entry("OCP, А");
    GtkWidget *bprot = gtk_button_new_with_label("Задать");
    g_signal_connect(bprot, "clicked", G_CALLBACK(on_rd_prot), a);
    gtk_grid_attach(GTK_GRID(grid), a->rd_e_ovp, 0, row, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), a->rd_e_ocp, 2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), bprot,       3, row++, 1, 1);

    a->rd_lbl_info = left_label("Вход: —");
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_info, 0, row++, 4, 1);

    a->rd_lbl_prot = left_label("Защита источника: —");
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_prot, 0, row++, 4, 1);

    a->rd_lbl_status = left_label("Готов");
    gtk_label_set_wrap(GTK_LABEL(a->rd_lbl_status), TRUE);
    gtk_grid_attach(GTK_GRID(grid), a->rd_lbl_status, 0, row++, 4, 1);

    GtkWidget *frame = gtk_frame_new("Источник Riden RD6018");
    gtk_frame_set_child(GTK_FRAME(frame), grid);
    return frame;
}

/* нижняя часть: нагрузочный тест, таблица, КПД */
static GtkWidget *build_bottom(App *a)
{
    GtkWidget *grid = new_grid();
    int row = 0;

    gtk_grid_attach(GTK_GRID(grid),
        left_label("Нагрузочный тест (нагрузка в CC, до 5 токов по очереди; пустое поле — шаг пропускается):"),
        0, row++, 6, 1);

    for (int k = 0; k < LET_STEPS; k++) {
        char ph[16]; snprintf(ph, sizeof ph, "I%d, A", k + 1);
        a->e_i[k] = num_entry(ph);
        gtk_grid_attach(GTK_GRID(grid), a->e_i[k], k, row, 1, 1);
    }
    a->e_steptime = num_entry("время/шаг, c");
    gtk_grid_attach(GTK_GRID(grid), a->e_steptime, LET_STEPS, row++, 1, 1);

    a->btn_let_start = gtk_button_new_with_label("Старт теста");
    a->e_sc_start = num_entry("Старт, А");
    a->e_sc_step  = num_entry("Шаг, А");
    a->e_sc_end   = num_entry("Стоп, А");
    GtkWidget *bscan = gtk_button_new_with_label("Поиск порога");
    g_signal_connect(bscan, "clicked", G_CALLBACK(on_scan_start), a);
    gtk_grid_attach(GTK_GRID(grid), a->e_sc_start, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_sc_step,  1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), a->e_sc_end,   2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), bscan,         3, row++, 3, 1);
    a->btn_let_stop  = gtk_button_new_with_label("Стоп");
    g_signal_connect(a->btn_let_start, "clicked", G_CALLBACK(on_let_start), a);
    g_signal_connect(a->btn_let_stop,  "clicked", G_CALLBACK(on_let_stop),  a);
    gtk_grid_attach(GTK_GRID(grid), a->btn_let_start, 0, row, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), a->btn_let_stop,  3, row++, 3, 1);

    GtkWidget *btn_table = gtk_button_new_with_label("Таблица замеров");
    GtkWidget *btn_snap  = gtk_button_new_with_label("➕ Снять строку");
    g_signal_connect(btn_table, "clicked", G_CALLBACK(on_toggle_table), a);
    g_signal_connect(btn_snap,  "clicked", G_CALLBACK(on_tbl_snap), a);
    gtk_grid_attach(GTK_GRID(grid), btn_table, 0, row, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), btn_snap,  2, row, 2, 1);

    a->lbl_eff = gtk_label_new("КПД (Pн / Pи): —");
    gtk_widget_add_css_class(a->lbl_eff, "eff");
    gtk_grid_attach(GTK_GRID(grid), a->lbl_eff, 4, row++, 2, 1);

    return grid;
}
static gboolean on_main_close(GtkWindow *w, gpointer data)
{
    (void)w;
    App * a = data;
    if(a->rd_timer > 0)
    {
        g_source_remove(a->rd_timer);
        a->rd_timer = 0;
    }
    if(a->et_timer > 0)
    {
        g_source_remove(a->et_timer);
        a->et_timer = 0;
    }
    return FALSE;
}
static void hosts_load(App *a)
{
    char * text = NULL;
    char * path = g_build_filename(g_get_user_config_dir(), "bench-gui", "hosts", NULL);
    if(g_file_get_contents(path, &text, NULL, NULL)==false)
    {
        g_free(path);
        return;
    }
    char ** lines = g_strsplit(text, "\n", 0);
    a->n_hosts = 0;
    for (int i = 0; lines[i] != NULL && a->n_hosts < 3; i++)
    {
        if(lines[i][0] == '\0')
            continue;
        snprintf(a->hosts[a->n_hosts], sizeof a->hosts[0], "%s", lines[i]);
        a->n_hosts ++;
    }
    g_strfreev(lines);
    g_free(text);
    g_free(path);
}
static void hosts_save(App *a, const char *host)
{
    char tmp[3][sizeof a->hosts[0]];
    int n = 0;
    snprintf(tmp[n++], sizeof tmp[0], "%s", host);
    for (int i = 0; i< a->n_hosts && n < 3; i++)
    {
        if(strcasecmp(a->hosts[i], host) == 0)
            continue;
        snprintf(tmp[n++], sizeof tmp[0], "%s", a->hosts[i]);
    }
    for(int k = 0; k < n; k++)
        snprintf(a->hosts[k], sizeof a->hosts[0], "%s", tmp[k]);
    a->n_hosts = n;

    char * dir = g_build_filename(g_get_user_config_dir(), "bench-gui", NULL);
    char * path = g_build_filename(dir, "hosts", NULL);
    g_mkdir_with_parents(dir, 0755);
    GString *s = g_string_new(NULL);
    for (int k = 0; k < a->n_hosts; k++)
    {
        g_string_append(s, a->hosts[k]);
        g_string_append_c(s, '\n');
    }
    g_file_set_contents(path,s->str, -1, NULL);
    g_string_free(s, TRUE);
    g_free(path);
    g_free(dir);
    hosts_fill_dd(a);
}
static void activate(GtkApplication *app, gpointer user_data)
{
    App *a = user_data;

    if (a->win) { gtk_window_present(GTK_WINDOW(a->win)); return; }

    /* приборы понимают только десятичную точку */
    setlocale(LC_NUMERIC, "C");
#ifdef _WIN32
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);
#endif

    a->tbl_rows = g_ptr_array_new_with_free_func(g_free);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        ".readout { font-size: 22pt; font-weight: bold; }"
        ".cc { color: #ff9e3d; }"
        ".cv { color: #6ee06e; }"
        ".eff { font-size: 13pt; font-weight: bold; }");
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *win = gtk_application_window_new(app);
    a->win = win;
    gtk_window_set_title(GTK_WINDOW(win), "Стенд: ET5410A+ / RD6018");
    gtk_window_set_icon_name(GTK_WINDOW(win), "utilities-system-monitor");
    gtk_window_set_default_size(GTK_WINDOW(win), 1000, 700);
    g_signal_connect(win, "close-request", G_CALLBACK(on_main_close), a);
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(vbox, 10); gtk_widget_set_margin_bottom(vbox, 10);
    gtk_widget_set_margin_start(vbox, 10); gtk_widget_set_margin_end(vbox, 10);
    gtk_window_set_child(GTK_WINDOW(win), vbox);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_set_homogeneous(GTK_BOX(hbox), TRUE);
    gtk_box_append(GTK_BOX(hbox), build_load_panel(a));
    gtk_box_append(GTK_BOX(hbox), build_rd_panel(a));
    gtk_box_append(GTK_BOX(vbox), hbox);
    gtk_box_append(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(vbox), build_bottom(a));

    build_table_window(a);                      /* скрытым: авто-лог шагов работает сразу */
    hosts_load(a);
    hosts_fill_dd(a);
    if(a->n_hosts > 0)
        gtk_editable_set_text(GTK_EDITABLE(a->rd_e_host),a->hosts[0]);
    gtk_window_present(GTK_WINDOW(win));
    /* первый опрос (и автопоиск) — сразу, дальше по таймерам */
    rd_poll_cb(a);
    et_poll_cb(a);
    a->rd_timer = g_timeout_add(250, rd_poll_cb, a);
    a->et_timer = g_timeout_add(500, et_poll_cb, a);
}
int main(int argc, char **argv)
{
    (void)argc;
    App a; memset(&a, 0, sizeof a);
    a.et.port = PORT_BAD;
    a.rd.mb.port = PORT_BAD;
    a.et.debug = (getenv("ET5410_DEBUG") != NULL);

#ifdef _WIN32
#include <Windows.h>
    if (!getenv("GSK_RENDERER")) g_setenv("GSK_RENDERER", "cairo", TRUE);
    SetConsoleOutputCP(CP_UTF8);
#if GTK_CHECK_VERSION(4, 20, 0)
    g_object_set(gtk_settings_get_default(), "gtk-interface-color-scheme",
                 GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
#else
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);
#endif
#endif

    a.et_env = getenv("ET5410_DEV");
    a.rd_env = getenv("RD6018_DEV");

    GtkApplication *app = gtk_application_new("org.kirill.bench", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), &a);
    int status = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app);

    if (et5410_ok(&a.et)) {
        char r[48];
        et5410_cmd(&a.et, "SYST:LOCA", r, sizeof r, 300);     /* вернуть нагрузку в ручной режим */
        et5410_close(&a.et);
    }
    if (a.rd_conn) rd6018_close(&a.rd);
    if (a.tbl_rows) g_ptr_array_unref(a.tbl_rows);
    return status;
}
