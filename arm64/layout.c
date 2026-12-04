// layout.c - flex and grid layout engine
#include "inOS.h"
#include "widget.h"

#define LAYOUT_FLEX_V 0
#define LAYOUT_FLEX_H 1

// flex layout: stack children vertically (V) or horizontally (H) with gap
void layout_flex(widget_t *parent, int dir, int gap) {
    int pos = 0;   // y for V, x for H
    for (int i = 0; i < parent->child_count; i++) {
        widget_t *c = parent->children[i];
        if (dir == LAYOUT_FLEX_V) {
            c->y = pos;
            c->x = 0;
            pos += c->h + gap;
        } else {
            c->x = pos;
            c->y = 0;
            pos += c->w + gap;
        }
    }
}

// grid layout: rows of cols columns, each row fixed height
void layout_grid(widget_t *parent, int cols, int row_h) {
    for (int i = 0; i < parent->child_count; i++) {
        int row = i / cols;
        int col = i % cols;
        int cell_w = parent->w / cols;
        parent->children[i]->x = col * cell_w;
        parent->children[i]->y = row * row_h;
        parent->children[i]->w = cell_w;
        parent->children[i]->h = row_h;
    }
}

// relayout: invalidate all children then apply parent's layout
// For now: caller must set parent->user_data layout params.
// Simple API: widget_relayout_flex(parent, dir, gap)
void widget_relayout_flex(widget_t *parent, int dir, int gap) {
    // invalidate old positions
    for (int i = 0; i < parent->child_count; i++) {
        invalidate_widget(parent->children[i]);
    }
    layout_flex(parent, dir, gap);
    // invalidate new positions
    for (int i = 0; i < parent->child_count; i++) {
        invalidate_widget(parent->children[i]);
    }
}
