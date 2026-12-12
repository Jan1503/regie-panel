#pragma once
// The wall's canvases: what runs on them and where they sit (ui_canvas.c). Call with the LVGL lock held.

// Lets the user pick an extension (category, then extension) and starts it on canvas. after runs once
// verpixeld answered (may be NULL).
void canvas_pick_content(const char *canvas, void (*after)(void));

// The canvas editor over the whole screen: the wall to scale, canvases to drag and size, add, remove, order,
// show/hide, opacity, content, save as layout. after runs when it closes (may be NULL).
void canvas_editor_open(void (*after)(void));
void canvas_editor_close(void);   // without after: the panel controls another wall now
