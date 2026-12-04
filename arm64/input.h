// input.h - input event queue (keyboard / mouse / touch)
#ifndef INPUT_H
#define INPUT_H

typedef enum {
    EV_NONE = 0,
    EV_KEY,             // key = ASCII char
    EV_TOUCH_DOWN,      // x, y = screen coords
    EV_TOUCH_MOVE,
    EV_TOUCH_UP,
    EV_MOUSE_MOVE,      // x, y = absolute coords
    EV_MOUSE_BTN        // button = 1=left, 2=right
} input_type_t;

typedef struct {
    int type;       // input_type_t
    int x, y;       // coords for touch/mouse
    int key;        // ASCII for keyboard
    int button;     // mouse button
    unsigned long ts; // timestamp (ms)
} input_event_t;

#define INPUT_QUEUE_CAP 64

void input_init(void);
int  input_push(const input_event_t *ev);    // returns 0 on success, -1 if full
int  input_poll(input_event_t *ev);          // returns 0 if event dequeued, -1 if empty
int  input_has_pending(void);                 // 1 if queue not empty
int  input_count(void);                       // current queue length

// convenience helpers
void input_push_key(int key);
void input_push_touch(int type, int x, int y);

// USB probe (called at boot)
void usb_input_init(void);

#endif
