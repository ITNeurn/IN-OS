// ui_main.c - UI main loop (driven by scheduler tick hook)
// Per degradation plan R2: kernel-mode independent task for now;
// EL0 userspace isolation deferred.
#include "inOS.h"
#include "widget.h"

static int g_ui_running = 0;
static int g_ui_heartbeat = 0;

static void ui_tick_hook(void) {
    if (!g_ui_running) return;
    // drain input queue -> dispatch
    input_event_t ev;
    while (input_poll(&ev) == 0) {
        event_dispatch(&ev);
    }
    // composite dirty regions
    composite_frame();
    g_ui_heartbeat++;
}

void ui_start(void) {
    if (g_ui_running) { kprintf("[ui] 已在运行\n"); return; }
    int rc = gui_fb_init();
    if (rc != 0) { kprintf("[ui] fb init failed rc=%d\n", rc); return; }
    g_ui_running = 1;
    g_ui_heartbeat = 0;
    sched_install_tick_hook(ui_tick_hook);
    kprintf("[ui] UI 主循环已启动 (tick hook 驱动)\n");
}

void ui_stop(void) {
    if (!g_ui_running) { kprintf("[ui] 未在运行\n"); return; }
    g_ui_running = 0;
    sched_install_tick_hook(0);
    kprintf("[ui] UI 主循环已停止 (心跳=%d)\n", g_ui_heartbeat);
}

int ui_is_running(void) { return g_ui_running; }
int ui_heartbeat(void) { return g_ui_heartbeat; }
