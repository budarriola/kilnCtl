/* LCD preview program: runs the real LCD pages on LVGL without a window and answers a text protocol on stdin/stdout.
 *   scenario <file> | press <x> <y> | release | unit C|F | speed <n> | frame | quit
 * `frame` answers "FRAME 320 480 <bytes>\n" followed by 307200 bytes of RGB565 little endian.
 * Replaces drivers/ui/lvgl_port.c (panel and touch hardware), lvgl_mem_psram.c and ui_worker.c. Reaches no network,
 * serial port or USB device: it reads the scenario file and the command lines, nothing else. */
#include <io.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "lvgl.h"
#include "kiln_ui.h"
#include "ui_theme.h"
#include "scenario.h"
#include "unit_pref.h"
#include "fake_time.h"
#include "fake_sysinfo.h"
#include "lvgl_port.h"
#include "touch_dev.h"
#include "esp_heap_caps.h"
#include "hal_sysinfo.h"

#define W 480
#define H 320
#define BUF_ROWS 40

static uint16_t s_fb[W * H];
static uint16_t s_buf1[W * BUF_ROWS], s_buf2[W * BUF_ROWS];
static lv_display_t *s_disp;
static lv_indev_t *s_indev;
static bool s_pressed;
static int s_px, s_py;
static bool s_ui_built;
static bool s_input_enabled = true;

/* ---- LVGL allocator (replaces the PSRAM allocator of the device) ---- */
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
void *lv_malloc_core(size_t size) { return malloc(size); }
void *lv_realloc_core(void *p, size_t n) { return realloc(p, n); }
void lv_free_core(void *p) { free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *mon) { (void)mon; }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

/* ---- display: partial render into small buffers, copied into one 320x480 frame buffer ---- */
static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)px;
    int w = a->x2 - a->x1 + 1;
    for (int y = a->y1; y <= a->y2; y++) {
        if (y < 0 || y >= H) { src += w; continue; }
        for (int x = 0; x < w; x++) { int dx = a->x1 + x; if (dx >= 0 && dx < W) s_fb[y * W + dx] = src[x]; }
        src += w;
    }
    lv_display_flush_ready(disp);
}

/* ---- touch: same path as the device (indev read callback, then the touch-group arbitration of lvgl_port.c) ---- */
static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->state = (s_pressed && s_input_enabled) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->point.x = s_px; data->point.y = s_py;
    if (s_pressed && s_input_enabled && ui_theme_touch_groups_active()) {
        lv_point_t raw = {.x = s_px, .y = s_py};
        lv_obj_t *hit = lv_indev_search_obj(lv_screen_active(), &raw);
        lv_obj_t *target = ui_theme_resolve_touch_target(hit, raw);
        if (target && target != hit) {
            lv_area_t c; lv_obj_get_coords(target, &c);
            data->point.x = (c.x1 + c.x2) / 2; data->point.y = (c.y1 + c.y2) / 2;
        }
    }
}

/* ---- the lvgl_port.h surface the pages use ---- */
void lvgl_port_get_last_raw_touch(uint16_t *x, uint16_t *y, uint16_t *z1) { *x = (uint16_t)s_px; *y = (uint16_t)s_py; *z1 = s_pressed ? 800 : 0; }
void lvgl_port_reload_touch_cal(void) {}
bool lvgl_port_touch_is_calibrated(void) { return true; }
touch_cal_support_t lvgl_port_touch_cal_support(void) { return TOUCH_CAL_SUPPORT_SELF_CALIBRATING; } /* calibration left out of the preview */
bool lvgl_port_touch_is_self_calibrating(void) { return true; }
void lvgl_port_set_input_enabled(bool e) { s_input_enabled = e; }
uint32_t lvgl_port_inject_touch(uint16_t x, uint16_t y, bool pressed) { (void)x; (void)y; (void)pressed; return 0; }
bool lvgl_port_get_inject_verdict(uint32_t seq, bool *sw) { (void)seq; if (sw) *sw = false; return false; }
size_t lvgl_port_collect_tap_targets(kiln_ui_tap_target_t *out, size_t max, bool *trunc, int32_t *dw, int32_t *dh)
{ (void)out; (void)max; if (trunc) *trunc = false; if (dw) *dw = W; if (dh) *dh = H; return 0; }
lv_indev_t *lvgl_port_get_indev(void) { return s_indev; }
void lvgl_port_get_flush_stats(uint32_t *l, uint32_t *m, uint32_t *c) { *l = 4000; *m = 9000; *c = 1; }

/* ---- time: LVGL, the firmware clock and the scenario clock advance together ---- */
static void lv_advance(double ms)
{
    uint32_t whole = (uint32_t)ms;
    if (whole == 0) return;
    fake_time_advance_ms(whole);
    lv_tick_inc(whole);
    lv_timer_handler();
}
static void pump_input(void) { for (int i = 0; i < 3; i++) lv_advance(40); }  /* lets the indev read and the click fire */

static void ensure_ui(void)
{
    if (s_ui_built) return;
    if (g_sc.zones == 0) { /* no scenario file yet: an idle three-zone kiln */
        g_sc.zones = 3; g_sc.setup_complete = true; g_sc.speed = 1;
        for (int i = 0; i < 3; i++) { static const char *n[3] = {"Top", "Middle", "Bottom"}; snprintf(g_sc.zone_names[i], sizeof(g_sc.zone_names[i]), "%s", n[i]);
            g_sc.temps[i] = (sc_temp_t){22 + i, 0, 20, 1300, 0.3, 0, 36}; }
        snprintf(g_sc.name, sizeof(g_sc.name), "default");
    }
    fake_time_advance_ms(3u * 3600u * 1000u);   /* the kiln has been up for 3 h */
    hal_sysinfo_build_info_t bi; memset(&bi, 0, sizeof(bi));
    snprintf(bi.version, sizeof(bi.version), "1.0.0-preview"); snprintf(bi.date, sizeof(bi.date), "Jan  1 2027"); snprintf(bi.time, sizeof(bi.time), "12:00:00"); bi.valid = true;
    fake_sysinfo_set_build_info(&bi);
    fake_sysinfo_set_reset_reason(HAL_RESET_POWERON);
    hal_sysinfo_partition_info_t part; memset(&part, 0, sizeof(part));
    snprintf(part.label, sizeof(part.label), "ota_0"); part.address = 0x110000; part.size = 0x300000;
    fake_sysinfo_set_running_partition(&part);
    fake_sysinfo_set_cpu_mhz(240);
    lv_init();
    s_disp = lv_display_create(W, H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(s_disp, flush_cb);
    lv_display_set_buffers(s_disp, s_buf1, s_buf2, sizeof(s_buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, touch_read_cb);
    lv_indev_set_display(s_indev, s_disp);
    kiln_ui_init();
    for (int i = 0; i < 40; i++) lv_advance(100);   /* 4 s of UI time: pages run their first refresh */
    s_ui_built = true;
}

static LARGE_INTEGER s_freq, s_last;
static void step_frame(void)
{
    ensure_ui();
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    double real_ms = (double)(now.QuadPart - s_last.QuadPart) * 1000.0 / (double)s_freq.QuadPart;
    s_last = now;
    if (real_ms > 2000.0) real_ms = 2000.0;
    { static double scale = -1; if (scale < 0) { const char *e = getenv("PREVIEW_TEST_TIME_SCALE"); scale = e ? atof(e) : 1.0; if (scale <= 0) scale = 1.0; }
      real_ms *= scale; }                           /* tests only: lets one real second stand for hours of clock */
    double ui_ms = real_ms * g_sc.speed;           /* paused: nothing moves */
    scenario_advance_ms(real_ms);
    int chunks = (int)(ui_ms / 500.0) + 1; if (chunks > 6) chunks = 6;
    for (int i = 0; i < chunks; i++) lv_advance(ui_ms / chunks);
    lv_advance(33);                                 /* one more pass so pending redraws are painted */
    lv_refr_now(s_disp);
}

static void write_frame(void)
{
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    step_frame();
    QueryPerformanceCounter(&t1);
    if (getenv("PREVIEW_TIMING")) fprintf(stderr, "step_frame %.1f ms\n", (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)s_freq.QuadPart);
    printf("FRAME %d %d %d\n", W, H, (int)sizeof(s_fb));
    fflush(stdout);
    fwrite(s_fb, 1, sizeof(s_fb), stdout);
    fflush(stdout);
}

/* ---- commands ---- */
static bool read_line(char *buf, size_t cap)   /* unbuffered: nothing past the line is consumed */
{
    size_t n = 0; char c;
    while (n + 1 < cap) {
        int r = _read(0, &c, 1);
        if (r <= 0) return false;
        if (c == '\n') break;
        if (c != '\r') buf[n++] = c;
    }
    buf[n] = 0;
    return true;
}

static char s_loaded_path[512];
static int s_restart_code = 42;
static void request_restart(const char *path)
{
    /* The pages keep file-scope state built for one scenario; a new scenario starts a fresh worker (see main). */
    char next[MAX_PATH];
    GetModuleFileNameA(NULL, next, MAX_PATH);
    strcat(next, ".next");
    FILE *f = fopen(next, "wb");
    if (f) { fprintf(f, "%s\n%d\n%g\n", path, g_sc.unit_f ? 1 : 0, g_sc.speed); fclose(f); }
    exit(s_restart_code);
}

static int worker(const char *first_scenario, int unit_f, double speed)
{
    _setmode(_fileno(stdout), _O_BINARY);
    QueryPerformanceFrequency(&s_freq); QueryPerformanceCounter(&s_last);
    g_sc.speed = speed > 0 ? speed : 1.0; g_sc.unit_f = unit_f != 0;
    if (first_scenario && *first_scenario && strcmp(first_scenario, "-")) { if (scenario_load(first_scenario)) snprintf(s_loaded_path, sizeof(s_loaded_path), "%s", first_scenario); }
    g_sc.unit_f = unit_f != 0; if (speed >= 0) g_sc.speed = speed;
    char line[600];
    while (read_line(line, sizeof(line))) {
        char arg[560] = ""; int x = 0, y = 0; double d = 0;
        if (!strncmp(line, "scenario ", 9)) {
            snprintf(arg, sizeof(arg), "%s", line + 9);
            if (s_ui_built || s_loaded_path[0]) { if (s_ui_built) request_restart(arg); }
            if (scenario_load(arg)) snprintf(s_loaded_path, sizeof(s_loaded_path), "%s", arg);
        } else if (sscanf(line, "press %d %d", &x, &y) == 2) {
            ensure_ui(); s_px = x; s_py = y; s_pressed = true; pump_input();
        } else if (!strcmp(line, "release")) {
            ensure_ui(); s_pressed = false; pump_input();
        } else if (!strncmp(line, "unit ", 5)) {
            g_sc.unit_f = (line[5] == 'F' || line[5] == 'f');
        } else if (sscanf(line, "speed %lf", &d) == 1) {
            g_sc.speed = d < 0 ? 0 : d;
        } else if (sscanf(line, "advance %lf", &d) == 1) {   /* extra: move the clocks on by d virtual ms (used by the tests) */
            ensure_ui();
            if (d > 600000.0) d = 600000.0;
            g_sc.t += d / 1000.0;
            double left = d;
            while (left > 0) { double c = left > 500 ? 500 : left; lv_advance(c); left -= c; }
            lv_refr_now(s_disp);
        } else if (!strcmp(line, "probe")) {   /* extra for tests: what the unit setting makes of 100 C */
            unit_pref_t u = unit_pref_get();
            printf("PROBE suffix=%s conv=%.1f\n", unit_pref_suffix(u), (double)unit_pref_convert(100.0f, u, UNIT_PREF_KIND_ABSOLUTE)); fflush(stdout);
        } else if (!strcmp(line, "frame")) {
            write_frame();
        } else if (!strcmp(line, "quit")) {
            return 0;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "--worker")) {
        return worker(argc > 2 ? argv[2] : "", argc > 3 ? atoi(argv[3]) : 0, argc > 4 ? atof(argv[4]) : 1.0);
    }
    /* Supervisor: runs the worker, and starts a fresh one whenever it asks for a new scenario. */
    char next[MAX_PATH]; GetModuleFileNameA(NULL, next, MAX_PATH); strcat(next, ".next");
    remove(next);
    char scen[512] = ""; int unit_f = 0; double speed = 1.0;
    if (argc >= 3 && !strcmp(argv[1], "--scenario")) snprintf(scen, sizeof(scen), "%s", argv[2]);
    /* The worker lives in a job object that is killed with this supervisor, so it can never outlive it. */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li; memset(&li, 0, sizeof(li));
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    for (;;) {
        char cmd[1400];
        snprintf(cmd, sizeof(cmd), "\"%s\" --worker \"%s\" %d %g", argv[0], scen[0] ? scen : "-", unit_f, speed);
        STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof(si)); si.cb = sizeof(si); memset(&pi, 0, sizeof(pi));
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) return 1;
        if (job) AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        intptr_t rc = (intptr_t)code;
        if (rc != 42) return (int)rc;
        FILE *f = fopen(next, "rb");
        if (!f) return 1;
        char l1[512] = "", l2[16] = "", l3[32] = "";
        if (fgets(l1, sizeof(l1), f)) { fgets(l2, sizeof(l2), f); fgets(l3, sizeof(l3), f); }
        fclose(f); remove(next);
        l1[strcspn(l1, "\r\n")] = 0;
        snprintf(scen, sizeof(scen), "%s", l1); unit_f = atoi(l2); speed = atof(l3);
    }
}
