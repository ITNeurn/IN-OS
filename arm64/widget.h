// widget.h - minimal widget tree model for UI toolkit
#ifndef WIDGET_H
#define WIDGET_H

#include "inOS.h"
#include "input.h"

#define WIDGET_MAX_CHILDREN 8
#define WIDGET_MAX_NAME 16

struct widget;
typedef struct widget widget_t;

// event handler: returns 1 if event consumed, 0 if not
typedef int (*widget_on_event_fn)(widget_t *w, const input_event_t *ev);
typedef void (*widget_draw_fn)(widget_t *w);

struct widget {
    int x, y, w, h;                    // bounds relative to parent
    char name[WIDGET_MAX_NAME];
    widget_t *parent;
    widget_t *children[WIDGET_MAX_CHILDREN];
    int child_count;
    void *user_data;                   // per-widget data (e.g. button label, on_click cb)
    widget_on_event_fn on_event;
    widget_draw_fn draw;
};

// lifecycle
widget_t *widget_create(const char *name, int x, int y, int w, int h);
void      widget_add_child(widget_t *parent, widget_t *child);
void      widget_destroy(widget_t *w);

// hit test: returns deepest widget containing (x, y) in global coords, or NULL
widget_t *widget_hit(widget_t *root, int gx, int gy);

// global-to-local conversion
void widget_global_pos(const widget_t *w, int *gx, int *gy);

// event dispatch: starts from window stack top, walks down via hit test
void event_dispatch(const input_event_t *ev);

// window stack management (used by wm.c)
void wm_push_window(widget_t *win);
void wm_pop_window(widget_t *win);
int  wm_window_count(void);
widget_t *wm_window_at(int idx);   // 0 = bottom, count-1 = top

// framebuffer public interface (implemented in gui.c)
int  gui_fb_init(void);            // call once to init ramfb from serial path
int  gui_fb_width(void);
int  gui_fb_height(void);
int  gui_fb_ready(void);
void gui_fb_fill(int x0, int y0, int x1, int y1, uint32_t c);
void gui_fb_putpx(int x, int y, uint32_t c);
void gui_fb_str(int x, int y, const char *s, uint32_t fg, uint32_t bg);

// window manager (wm.c)
widget_t *wm_open_window(int x, int y, int w, int h, const char *title);
void     wm_render_all(void);

// dirty-region compositor (composite.c)
void invalidate_rect(int x0, int y0, int x1, int y1);
void invalidate_widget(widget_t *w);
void composite_frame(void);
int  composite_dirty_count(void);
int  composite_frames_drawn(void);
int  composite_idle_frames(void);

// layout engine (layout.c)
#define LAYOUT_FLEX_V 0
#define LAYOUT_FLEX_H 1
void layout_flex(widget_t *parent, int dir, int gap);
void layout_grid(widget_t *parent, int cols, int row_h);
void widget_relayout_flex(widget_t *parent, int dir, int gap);

// basic controls (widgets.c)
widget_t *widget_button(widget_t *parent, int x, int y, int w, int h,
                         const char *label, void (*on_click)(widget_t *));
widget_t *widget_label(widget_t *parent, int x, int y, const char *text);
widget_t *widget_edit(widget_t *parent, int x, int y, int w,
                        const char *initial, void (*on_commit)(widget_t *, const char *));
widget_t *widget_list(widget_t *parent, int x, int y, int w, int h,
                       const char **items, int count,
                       void (*on_select)(widget_t *, int, const char *));

// colors (32bpp RGBA, byte order matches fb_map)
#define COLOR_BG       0xFF142748   // dark blue gradient base
#define COLOR_WIN_BG    0xFFE8E8E8   // light window background
#define COLOR_WIN_TITLE 0xFF204080   // dark blue title bar
#define COLOR_WIN_TEXT   0xFFFFFFFF   // white text on title
#define COLOR_WIN_BORDER 0xFF606060   // gray border
#define COLOR_BUTTON_BG  0xFF3080F0   // blue button
#define COLOR_BUTTON_TXT 0xFFFFFFFF    // white button text
#define COLOR_LABEL_TXT  0xFF202020   // dark label text

#endif
