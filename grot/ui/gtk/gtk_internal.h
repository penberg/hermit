/*
 * Internal shared state and helpers for the Linux GTK4 + libadwaita frontend.
 */

#ifndef GROT_GTK_INTERNAL_H
#define GROT_GTK_INTERNAL_H

#include "../ui.h"

#include <adwaita.h>
#include <cairo.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  int32_t x, y, w, h;
  char *label;
  bool active;
} MapLane;

typedef struct {
  int32_t x1, y1, x2, y2;
  int32_t style; /* 0 dim, 1 up, 2 down */
  bool same_row;
} MapEdge;

typedef struct {
  int32_t mod_id;
  int32_t x, y, w, h;
  char *title;
  char *sub;
  int32_t dot_color;
  int32_t highlight_kind; /* 0 norm, 1 focus, 2 up, 3 down */
  bool dimmed;
} MapNode;

typedef struct {
  char *tag;
  char *name;
  char *sub;
  int32_t act_kind;
  int32_t act_id;
} PaletteItem;

typedef struct {
  int32_t kind;
  int32_t arg0;
  int32_t arg1;
  char *text;
  size_t text_len;
} QueuedEvent;

typedef struct {
  bool quit_requested;
  GtkCssProvider *css;
  GtkWidget *window;
  GtkWidget *cmd_center_label;

  /* Left rail */
  GtkWidget *rail_box;

  /* Split panes & center stage */
  GtkWidget *inner_paned;
  bool inner_paned_initialized;
  GtkWidget *center_stack; /* "map" | "code" */
  GtkWidget *map_area;

  /* Code viewer */
  GtkWidget *code_path_label;
  GtkWidget *code_view;
  GtkTextBuffer *code_buf;
  GtkWidget *code_gutter;
  int32_t code_mod_id;
  int32_t code_hl_line;

  /* Right inspector */
  GtkWidget *insp_body;
  GtkWidget *cur_pills_wrap;

  /* Command palette modal */
  GtkWidget *pal_win;
  GtkWidget *pal_entry;
  GtkWidget *pal_list;
  PaletteItem *pal_items;
  size_t pal_count, pal_cap;
  int *pal_hits;
  size_t pal_hit_count;
  int pal_sel;

  /* System Map scene + camera */
  int32_t map_w, map_h;
  int32_t map_focus_id;
  int32_t hovered_mod_id;

  MapLane *lanes;
  size_t lane_count, lane_cap;
  MapEdge *edges;
  size_t edge_count, edge_cap;
  MapNode *nodes;
  size_t node_count, node_cap;

  double cam_x, cam_y, cam_zoom;
  bool cam_valid;
  bool cam_user_adjusted;
  int32_t cam_key_w, cam_key_h;
  int32_t map_last_w, map_last_h;
  bool dragging;
  bool dragged;
  double drag_cam_x, drag_cam_y;
  double pointer_x, pointer_y;

  /* Event queue */
  QueuedEvent queue[64];
  int q_head, q_tail;
  QueuedEvent cur_ev;
} GtkApp;

extern GtkApp G;

/* Shared utilities (gtk_app.c) */
char *grot_dup_slice(const void *ptr, size_t len);
bool grot_str_contains_ci(const char *hay, const char *needle);
void grot_push_event(int32_t kind, int32_t arg0, int32_t arg1, const char *text, size_t len);
void grot_push_ev(int32_t kind, int32_t arg0, int32_t arg1);
void grot_push_act_event(int32_t act_kind, int32_t act_id);
void grot_clear_box(GtkWidget *box);
const char *grot_dot_css_class(int32_t color);
const char *grot_txt_css_class(int32_t color);
void grot_connect_action_btn(GtkWidget *btn, int32_t kind, int32_t arg0, int32_t arg1);
void grot_connect_act_target(GtkWidget *btn, int32_t act_kind, int32_t act_id);

/* Subview builders & cross-module hooks */
GtkWidget *grot_gtk_build_rail(void);
GtkWidget *grot_gtk_build_map(void);
GtkWidget *grot_gtk_build_code(void);
GtkWidget *grot_gtk_build_inspector(void);
void grot_gtk_build_palette(GtkWidget *parent_window);
void grot_gtk_open_palette(void);
void grot_gtk_reset_map_camera(void);

#endif /* GROT_GTK_INTERNAL_H */
