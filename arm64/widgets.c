// widgets.c - basic controls: button, label, edit, list
#include "inOS.h"
#include "widget.h"

// ---- button ----
typedef struct {
    char label[48];
    void (*on_click)(widget_t *w);
} button_data_t;

static button_data_t g_btn_pool[16];
static int g_btn_idx = 0;

static void button_draw(widget_t *w) {
    button_data_t *bd = (button_data_t *)w->user_data;
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    gui_fb_fill(gx, gy, gx + w->w - 1, gy + w->h - 1, COLOR_BUTTON_BG);
    gui_fb_str(gx + 4, gy + (w->h - 8) / 2, bd->label, COLOR_BUTTON_TXT, COLOR_BUTTON_BG);
}

static int button_on_event(widget_t *w, const input_event_t *ev) {
    button_data_t *bd = (button_data_t *)w->user_data;
    if (ev->type == EV_TOUCH_DOWN) {
        if (bd->on_click) bd->on_click(w);
        return 1;   // consumed
    }
    return 0;
}

widget_t *widget_button(widget_t *parent, int x, int y, int w, int h,
                         const char *label, void (*on_click)(widget_t *)) {
    if (g_btn_idx >= 16) return 0;
    button_data_t *bd = &g_btn_pool[g_btn_idx++];
    int i = 0;
    while (label[i] && i < 47) { bd->label[i] = label[i]; i++; }
    bd->label[i] = 0;
    bd->on_click = on_click;

    widget_t *b = widget_create("button", x, y, w, h);
    b->user_data = bd;
    b->draw = button_draw;
    b->on_event = button_on_event;
    if (parent) widget_add_child(parent, b);
    return b;
}

// ---- label ----
typedef struct {
    char text[64];
} label_data_t;

static label_data_t g_lbl_pool[16];
static int g_lbl_idx = 0;

static void label_draw(widget_t *w) {
    label_data_t *ld = (label_data_t *)w->user_data;
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    gui_fb_str(gx, gy, ld->text, COLOR_LABEL_TXT, COLOR_WIN_BG);
}

widget_t *widget_label(widget_t *parent, int x, int y, const char *text) {
    if (g_lbl_idx >= 16) return 0;
    label_data_t *ld = &g_lbl_pool[g_lbl_idx++];
    int i = 0;
    while (text[i] && i < 63) { ld->text[i] = text[i]; i++; }
    ld->text[i] = 0;

    int wlen = 0;
    while (text[wlen]) wlen++;
    widget_t *l = widget_create("label", x, y, wlen * 8, 8);
    l->user_data = ld;
    l->draw = label_draw;
    if (parent) widget_add_child(parent, l);
    return l;
}

// ---- edit (simple text input) ----
typedef struct {
    char buf[64];
    int len;
    void (*on_commit)(widget_t *w, const char *text);
} edit_data_t;

static edit_data_t g_edit_pool[8];
static int g_edit_idx = 0;

static void edit_draw(widget_t *w) {
    edit_data_t *ed = (edit_data_t *)w->user_data;
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    gui_fb_fill(gx, gy, gx + w->w - 1, gy + w->h - 1, 0xFFFFFFFF);  // white bg
    gui_fb_str(gx + 2, gy + (w->h - 8) / 2, ed->buf, COLOR_LABEL_TXT, 0xFFFFFFFF);
}

static int edit_on_event(widget_t *w, const input_event_t *ev) {
    edit_data_t *ed = (edit_data_t *)w->user_data;
    if (ev->type == EV_KEY) {
        if (ev->key == '\n' || ev->key == '\r') {
            if (ed->on_commit) ed->on_commit(w, ed->buf);
            return 1;
        }
        if (ev->key == 0x7F || ev->key == 0x08) {   // backspace
            if (ed->len > 0) ed->len--;
            ed->buf[ed->len] = 0;
            return 1;
        }
        if (ed->len < 63 && ev->key >= 0x20 && ev->key < 0x7F) {
            ed->buf[ed->len++] = (char)ev->key;
            ed->buf[ed->len] = 0;
            return 1;
        }
    }
    return 0;
}

widget_t *widget_edit(widget_t *parent, int x, int y, int w,
                        const char *initial, void (*on_commit)(widget_t *, const char *)) {
    if (g_edit_idx >= 8) return 0;
    edit_data_t *ed = &g_edit_pool[g_edit_idx++];
    int i = 0;
    while (initial[i] && i < 63) { ed->buf[i] = initial[i]; i++; }
    ed->buf[i] = 0;
    ed->len = i;
    ed->on_commit = on_commit;

    widget_t *e = widget_create("edit", x, y, w, 20);
    e->user_data = ed;
    e->draw = edit_draw;
    e->on_event = edit_on_event;
    if (parent) widget_add_child(parent, e);
    return e;
}

// ---- list (simple vertical list) ----
typedef struct {
    const char **items;
    int count;
    int selected;
    void (*on_select)(widget_t *w, int idx, const char *item);
} list_data_t;

static list_data_t g_list_pool[8];
static int g_list_idx = 0;

static void list_draw(widget_t *w) {
    list_data_t *ld = (list_data_t *)w->user_data;
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    gui_fb_fill(gx, gy, gx + w->w - 1, gy + w->h - 1, 0xFFFFFFFF);
    for (int i = 0; i < ld->count && i < (w->h / 12); i++) {
        uint32_t bg = (i == ld->selected) ? 0xFF3080F0 : 0xFFFFFFFF;
        uint32_t fg = (i == ld->selected) ? 0xFFFFFFFF : COLOR_LABEL_TXT;
        gui_fb_str(gx + 2, gy + 2 + i * 12, ld->items[i], fg, bg);
    }
}

static int list_on_event(widget_t *w, const input_event_t *ev) {
    list_data_t *ld = (list_data_t *)w->user_data;
    if (ev->type == EV_TOUCH_DOWN) {
        int gx, gy;
        widget_global_pos(w, &gx, &gy);
        int rel_y = ev->y - gy;
        int idx = rel_y / 12;
        if (idx >= 0 && idx < ld->count) {
            ld->selected = idx;
            if (ld->on_select) ld->on_select(w, idx, ld->items[idx]);
            invalidate_widget(w);
            return 1;
        }
    }
    return 0;
}

widget_t *widget_list(widget_t *parent, int x, int y, int w, int h,
                       const char **items, int count,
                       void (*on_select)(widget_t *, int, const char *)) {
    if (g_list_idx >= 8) return 0;
    list_data_t *ld = &g_list_pool[g_list_idx++];
    ld->items = items;
    ld->count = count;
    ld->selected = 0;
    ld->on_select = on_select;

    widget_t *l = widget_create("list", x, y, w, h);
    l->user_data = ld;
    l->draw = list_draw;
    l->on_event = list_on_event;
    if (parent) widget_add_child(parent, l);
    return l;
}
