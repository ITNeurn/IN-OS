// input.c - input event queue implementation
// Ring buffer. SPSC: cli.c pushes (keyboard), UI task polls.
#include "inOS.h"
#include "input.h"

static input_event_t g_queue[INPUT_QUEUE_CAP];
static int g_head = 0;   // next write index
static int g_tail = 0;   // next read index
static int g_count = 0;

static int g_usb_available = 0;

void input_init(void) {
    g_head = g_tail = g_count = 0;
}

int input_count(void) { return g_count; }
int input_has_pending(void) { return g_count > 0; }

int input_push(const input_event_t *ev) {
    if (g_count >= INPUT_QUEUE_CAP) return -1;
    g_queue[g_head] = *ev;
    g_head = (g_head + 1) % INPUT_QUEUE_CAP;
    g_count++;
    return 0;
}

int input_poll(input_event_t *ev) {
    if (g_count == 0) return -1;
    *ev = g_queue[g_tail];
    g_tail = (g_tail + 1) % INPUT_QUEUE_CAP;
    g_count--;
    return 0;
}

void input_push_key(int key) {
    input_event_t ev;
    ev.type = EV_KEY;
    ev.x = 0; ev.y = 0;
    ev.key = key;
    ev.button = 0;
    ev.ts = plat_tick_ms();
    input_push(&ev);
}

void input_push_touch(int type, int x, int y) {
    input_event_t ev;
    ev.type = type;
    ev.x = x; ev.y = y;
    ev.key = 0;
    ev.button = 0;
    ev.ts = plat_tick_ms();
    input_push(&ev);
}

// USB input probe: QEMU virt may or may not include a USB host controller.
// We attempt a lightweight read; if the address is unmapped it would fault,
// so for safety we just declare USB unavailable and rely on UART keyboard
// plus software-injected touch events.
void usb_input_init(void) {
    // QEMU virt USB host controller detection would require probing
    // 0x3c000000 (dwc2) and validating the HCID. Skipping for now
    // to avoid MMU faults. We expose the software path instead.
    g_usb_available = 0;
    kprintf("[input] USB 输入: 未探测 (降级为串口键盘 + 触摸注入)\n");
    kprintf("[input] 事件队列就绪: 容量=%d\n", INPUT_QUEUE_CAP);
}
