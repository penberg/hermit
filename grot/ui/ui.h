/*
 * Platform-neutral UI bridge for grot, the Hermit workshop.
 *
 * Implementations:
 *   - ui/gtk/gtk_ui.c   (Linux GTK4 + libadwaita + Cairo + Pango)
 *   - ui/macos/         (macOS native Swift + AppKit + SwiftUI + CoreGraphics)
 */

#ifndef GROT_UI_H
#define GROT_UI_H

#include <stddef.h>
#include <stdint.h>

/* Events returned by grot_ui_poll_event() */
#define GROT_EV_NONE         0
#define GROT_EV_QUIT         1
#define GROT_EV_OPEN_FOLDER  2   /* text = folder path */
#define GROT_EV_SELECT_ALL   3   /* clear selection, show full System Map */
#define GROT_EV_SELECT_MOD   4   /* arg0 = mod_id */
#define GROT_EV_OPEN_FILE    5   /* arg0 = mod_id, arg1 = line */
#define GROT_EV_OPEN_TYPE    6   /* arg0 = type_id */
#define GROT_EV_OPEN_FN      7   /* arg0 = fn_id */
#define GROT_EV_RELOAD_WS    8   /* reload workspace from disk */
#define GROT_EV_BACK_TO_MAP  9   /* return from code view to map */

/* Visual dot / semantic colors */
#define GROT_DOT_DIM     0
#define GROT_DOT_GREEN   1
#define GROT_DOT_RED     2
#define GROT_DOT_AMBER   3
#define GROT_DOT_PURPLE  4
#define GROT_DOT_BLUE    5

/* Clickable item / pill target kinds */
#define GROT_ACT_NONE    0
#define GROT_ACT_MOD     1
#define GROT_ACT_TYPE    2
#define GROT_ACT_FN      3
#define GROT_ACT_FILE    4

/* Lifecycle */
int32_t grot_ui_init(void *title_ptr, size_t title_len);
void    grot_ui_shutdown(void);
void    grot_ui_set_title(void *title_ptr, size_t title_len);
void    grot_ui_frame_begin(void);
void    grot_ui_frame_end(void);

/* Event polling */
int32_t grot_ui_poll_event(void);
int32_t grot_ui_event_arg0(void);
int32_t grot_ui_event_arg1(void);
size_t  grot_ui_event_text_len(void);
uint8_t grot_ui_event_text_byte(size_t idx);

/* Left Rail (module list only) */
void grot_ui_rail_begin(int32_t map_all_active);
void grot_ui_rail_group(void *label_ptr, size_t label_len);
void grot_ui_rail_mod(int32_t mod_id, void *name_ptr, size_t name_len,
                      int32_t dot_color, int32_t active);
void grot_ui_rail_end(void);

/* Center Stage: System Map */
void grot_ui_map_begin(int32_t total_w, int32_t total_h, int32_t focus_mod_id);
void grot_ui_map_lane(int32_t x, int32_t y, int32_t w, int32_t h,
                      void *label_ptr, size_t label_len, int32_t active);
void grot_ui_map_edge(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                      int32_t style /* 0 dim, 1 up, 2 down */, int32_t same_row);
void grot_ui_map_node(int32_t mod_id, int32_t x, int32_t y, int32_t w, int32_t h,
                      void *title_ptr, size_t title_len,
                      void *sub_ptr, size_t sub_len,
                      int32_t dot_color, int32_t highlight_kind /* 0 norm, 1 focus, 2 up, 3 down */,
                      int32_t dimmed);
void grot_ui_map_end(void);

/* Center Stage: Code Editor */
void grot_ui_code_show(int32_t mod_id,
                       void *path_ptr, size_t path_len,
                       void *source_ptr, size_t source_len,
                       int32_t hl_line);

/* Right Inspector */
void grot_ui_insp_begin(void *title_ptr, size_t title_len,
                        void *sub_ptr, size_t sub_len,
                        int32_t action_kind, int32_t action_id,
                        void *action_lbl_ptr, size_t action_lbl_len);
void grot_ui_insp_doc(void *text_ptr, size_t text_len);
void grot_ui_insp_section(void *title_ptr, size_t title_len);
void grot_ui_insp_pills_begin(void);
void grot_ui_insp_pill(void *label_ptr, size_t label_len,
                       int32_t act_kind, int32_t act_id, int32_t color);
void grot_ui_insp_pills_end(void);
void grot_ui_insp_item(void *prefix_ptr, size_t prefix_len,
                       void *label_ptr, size_t label_len,
                       int32_t color, int32_t act_kind, int32_t act_id);
void grot_ui_insp_clause(void *prefix_ptr, size_t prefix_len,
                         void *expr_ptr, size_t expr_len, int32_t color);
void grot_ui_insp_end(void);

/* Command Palette */
void grot_ui_palette_begin(void);
void grot_ui_palette_item(void *tag_ptr, size_t tag_len,
                          void *name_ptr, size_t name_len,
                          void *sub_ptr, size_t sub_len,
                          int32_t act_kind, int32_t act_id);
void grot_ui_palette_end(void);

#endif /* GROT_UI_H */
