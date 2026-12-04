// widget.c - widget tree, hit test, event dispatch
#include "inOS.h"
#include "widget.h"

#define WIDGET_POOL_SIZE 32
static widget_t g_widget_pool[WIDGET_POOL_SIZE];
static int g_widget_pool_used = 0;

// window stack (z-order: index 0 = bottom, top = last)
#define WM_MAX_WINDOWS 8
static widget_t *g_window_stack[WM_MAX_WINDOWS];
static int g_window_count = 0;

widget_t *widget_create(const char *name, int x, int y, int width, int height) {
    if (g_widget_pool_used >= WIDGET_POOL_SIZE) return 0;
    widget_t *w = &g_widget_pool[g_widget_pool_used++];
    int i = 0;
    while (name[i] && i < WIDGET_MAX_NAME - 1) { w->name[i] = name[i]; i++; }
    w->name[i] = 0;
    w->x = x; w->y = y; w->w = width; w->h = height;
    w->parent = 0;
    w->child_count = 0;
    w->user_data = 0;
    w->on_event = 0;
    w->draw = 0;
    for (int c = 0; c < WIDGET_MAX_CHILDREN; c++) w->children[c] = 0;
    return w;
}

void widget_add_child(widget_t *parent, widget_t *child) {
    if (!parent || !child) return;
    if (parent->child_count >= WIDGET_MAX_CHILDREN) return;
    child->parent = parent;
    parent->children[parent->child_count++] = child;
}

void widget_destroy(widget_t *w) {
    // simple: no-op for now (static pool); detach from parent
    if (w && w->parent) {
        for (int i = 0; i < w->parent->child_count; i++) {
            if (w->parent->children[i] == w) {
                w->parent->children[i] = w->parent->children[w->parent->child_count - 1];
                w->parent->children[w->parent->child_count - 1] = 0;
                w->parent->child_count--;
                break;
            }
        }
    }
}

void widget_global_pos(const widget_t *w, int *gx, int *gy) {
    int x = w->x, y = w->y;
    const widget_t *p = w->parent;
    while (p) {
        x += p->x;
        y += p->y;
        p = p->parent;
    }
    *gx = x; *gy = y;
}

// hit test: returns deepest widget containing (gx, gy), or NULL
widget_t *widget_hit(widget_t *root, int gx, int gy) {
    if (!root) return 0;
    int rx, ry;
    widget_global_pos(root, &rx, &ry);
    if (gx < rx || gx >= rx + root->w || gy < ry || gy >= ry + root->h) return 0;
    // walk children from top (last added = on top)
    for (int i = root->child_count - 1; i >= 0; i--) {
        widget_t *hit = widget_hit(root->children[i], gx, gy);
        if (hit) return hit;
    }
    return root;
}

// ---- window stack ----
void wm_push_window(widget_t *win) {
    if (g_window_count >= WM_MAX_WINDOWS) return;
    g_window_stack[g_window_count++] = win;
}

void wm_pop_window(widget_t *win) {
    for (int i = 0; i < g_window_count; i++) {
        if (g_window_stack[i] == win) {
            for (int j = i; j < g_window_count - 1; j++)
                g_window_stack[j] = g_window_stack[j + 1];
            g_window_stack[g_window_count - 1] = 0;
            g_window_count--;
            return;
        }
    }
}

int wm_window_count(void) { return g_window_count; }
widget_t *wm_window_at(int idx) {
    if (idx < 0 || idx >= g_window_count) return 0;
    return g_window_stack[idx];
}

// event dispatch: from top window down, hit test, call on_event
void event_dispatch(const input_event_t *ev) {
    for (int i = g_window_count - 1; i >= 0; i--) {
        widget_t *win = g_window_stack[i];
        widget_t *target = widget_hit(win, ev->x, ev->y);
        if (target) {
            // walk up from target to window; call on_event until one consumes
            widget_t *cur = target;
            while (cur) {
                if (cur->on_event && cur->on_event(cur, ev)) return;
                cur = cur->parent;
            }
            return;
        }
    }
}
