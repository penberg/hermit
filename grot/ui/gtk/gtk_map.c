/*
 * Cairo + Pango System Map canvas, camera, gestures, and scene ingestion.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void fit_map_camera_for_size(int view_w, int view_h) {
  if (view_w < 100 || view_h < 100) return;
  double pad = 28.0;
  double aw = (double)view_w - pad * 2.0;
  double ah = (double)view_h - pad * 2.0;
  if (aw < 100.0) aw = 100.0;
  if (ah < 100.0) ah = 100.0;
  double tw = G.map_w > 1 ? (double)G.map_w : 640.0;
  double th = G.map_h > 1 ? (double)G.map_h : 420.0;
  double zx = aw / tw;
  double zy = ah / th;
  double z = zx < zy ? zx : zy;
  if (z > 1.0) z = 1.0;
  if (z < 0.25) z = 0.25;
  G.cam_zoom = z;
  G.cam_x = (tw - (double)view_w / z) * 0.5;
  G.cam_y = (th - (double)view_h / z) * 0.5;
  G.cam_valid = true;
}

static void fit_map_camera(void) {
  fit_map_camera_for_size(gtk_widget_get_width(G.map_area),
                          gtk_widget_get_height(G.map_area));
}

void grot_gtk_reset_map_camera(void) {
  G.cam_valid = false;
  G.cam_user_adjusted = false;
}

static void on_map_resize(GtkDrawingArea *area, int width, int height, gpointer ud) {
  (void)area; (void)ud;
  if (width < 100 || height < 100) return;
  int old_w = G.map_last_w;
  int old_h = G.map_last_h;
  G.map_last_w = width;
  G.map_last_h = height;

  if (!G.cam_valid || !G.cam_user_adjusted) {
    fit_map_camera_for_size(width, height);
  } else if (old_w >= 100 && old_h >= 100) {
    /* Keep the world point at the viewport center steady during window/split resize. */
    double dw = (double)(width - old_w);
    double dh = (double)(height - old_h);
    G.cam_x -= (dw * 0.5) / G.cam_zoom;
    G.cam_y -= (dh * 0.5) / G.cam_zoom;
  }
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
  cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
  cairo_close_path(cr);
}

static void set_dot_rgba(cairo_t *cr, int32_t dot, double alpha) {
  switch (dot) {
    case GROT_DOT_GREEN:  cairo_set_source_rgba(cr, 0.22, 0.70, 0.47, alpha); return;
    case GROT_DOT_RED:    cairo_set_source_rgba(cr, 0.90, 0.33, 0.35, alpha); return;
    case GROT_DOT_AMBER:  cairo_set_source_rgba(cr, 0.89, 0.67, 0.27, alpha); return;
    case GROT_DOT_PURPLE: cairo_set_source_rgba(cr, 0.65, 0.55, 0.98, alpha); return;
    case GROT_DOT_BLUE:   cairo_set_source_rgba(cr, 0.49, 0.53, 0.97, alpha); return;
    default:              cairo_set_source_rgba(cr, 0.32, 0.35, 0.40, alpha); return;
  }
}

static void draw_text_pango(cairo_t *cr, const char *text, double x, double y,
                            const char *font_desc, int max_w) {
  if (!text || !text[0]) return;
  PangoLayout *ly = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string(font_desc);
  pango_layout_set_font_description(ly, fd);
  pango_layout_set_text(ly, text, -1);
  if (max_w > 0) {
    pango_layout_set_width(ly, max_w * PANGO_SCALE);
    pango_layout_set_ellipsize(ly, PANGO_ELLIPSIZE_END);
  }
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, ly);
  pango_font_description_free(fd);
  g_object_unref(ly);
}

static void draw_arrow_head(cairo_t *cr, double tip_x, double tip_y, double from_x, double from_y, double sz) {
  double ang = atan2(tip_y - from_y, tip_x - from_x);
  double a1 = ang + M_PI - 0.38;
  double a2 = ang + M_PI + 0.38;
  cairo_move_to(cr, tip_x, tip_y);
  cairo_line_to(cr, tip_x + sz * cos(a1), tip_y + sz * sin(a1));
  cairo_line_to(cr, tip_x + sz * cos(a2), tip_y + sz * sin(a2));
  cairo_close_path(cr);
  cairo_fill(cr);
}

static void on_map_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
  (void)area; (void)ud;
  if (!G.cam_valid) fit_map_camera_for_size(width, height);

  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
  cairo_font_options_t *fopt = cairo_font_options_create();
  cairo_font_options_set_antialias(fopt, CAIRO_ANTIALIAS_SUBPIXEL);
  cairo_font_options_set_hint_style(fopt, CAIRO_HINT_STYLE_SLIGHT);
  cairo_set_font_options(cr, fopt);
  cairo_font_options_destroy(fopt);

  /* Obsidian canvas */
  cairo_set_source_rgb(cr, 0.031, 0.035, 0.043);
  cairo_paint(cr);

  if (!G.cam_valid) return;

  /* Subtle dot grid (smoothly fades out at low zoom) */
  double step = 24.0 * G.cam_zoom;
  if (step >= 8.0) {
    double fade = (step - 8.0) / 8.0;
    if (fade > 1.0) fade = 1.0;
    double ox = fmod(-G.cam_x * G.cam_zoom, step);
    double oy = fmod(-G.cam_y * G.cam_zoom, step);
    if (ox < 0) ox += step;
    if (oy < 0) oy += step;
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.042 * fade);
    for (double gx = ox; gx < width; gx += step) {
      for (double gy = oy; gy < height; gy += step) {
        cairo_arc(cr, gx, gy, 0.9, 0, 2.0 * M_PI);
        cairo_fill(cr);
      }
    }
  }

  cairo_save(cr);
  cairo_scale(cr, G.cam_zoom, G.cam_zoom);
  cairo_translate(cr, -G.cam_x, -G.cam_y);

  /* 1. Minimal layer labels (no heavy swimlane boxes) */
  for (size_t i = 0; i < G.lane_count; i++) {
    MapLane *ln = &G.lanes[i];
    double alpha = ln->active ? 1.0 : 0.20;
    if (ln->label && ln->label[0]) {
      char up[128];
      size_t k = 0;
      for (; ln->label[k] && k + 1 < sizeof(up); k++) {
        up[k] = (char)toupper((unsigned char)ln->label[k]);
      }
      up[k] = '\0';
      cairo_set_source_rgba(cr, 0.34, 0.37, 0.44, alpha);
      draw_text_pango(cr, up, ln->x + 12.0, ln->y + 4.0, "Adwaita Mono Bold 7.8", ln->w - 24);
    }
  }

  /* 2. Bezier dependency edges */
  for (size_t i = 0; i < G.edge_count; i++) {
    MapEdge *e = &G.edges[i];
    double lw = 1.0;
    if (e->style == 1) {
      cairo_set_source_rgba(cr, 0.54, 0.58, 1.00, 0.90);
      lw = 1.65;
    } else if (e->style == 2) {
      cairo_set_source_rgba(cr, 0.83, 0.86, 0.90, 0.80);
      lw = 1.65;
    } else {
      double dim_a = (G.map_focus_id >= 0) ? 0.055 : 0.28;
      cairo_set_source_rgba(cr, 0.38, 0.42, 0.49, dim_a);
      lw = 1.0;
    }
    cairo_set_line_width(cr, lw);
    double cx2, cy2;
    cairo_move_to(cr, e->x1, e->y1);
    if (e->same_row) {
      double mx = 0.5 * (e->x1 + e->x2);
      double my = e->y1 + 26.0;
      cairo_curve_to(cr, mx, my, mx, my, e->x2, e->y2);
      cx2 = mx; cy2 = my;
    } else {
      double my = 0.5 * (e->y1 + e->y2);
      cairo_curve_to(cr, e->x1, my, e->x2, my, e->x2, e->y2);
      cx2 = e->x2; cy2 = my;
    }
    cairo_stroke(cr);
    draw_arrow_head(cr, e->x2, e->y2, cx2, cy2, e->style > 0 ? 6.0 : 4.5);
  }

  /* 3. Module cards */
  for (size_t i = 0; i < G.node_count; i++) {
    MapNode *nd = &G.nodes[i];
    bool is_hov = (nd->mod_id == G.hovered_mod_id);
    double alpha = nd->dimmed ? (is_hov ? 0.55 : 0.14) : 1.0;

    if (nd->highlight_kind == 1) {
      rounded_rect(cr, nd->x - 3.0, nd->y - 3.0, nd->w + 6.0, nd->h + 6.0, 10.5);
      cairo_set_source_rgba(cr, 0.49, 0.53, 0.97, 0.16);
      cairo_fill(cr);
    }

    if (!nd->dimmed) {
      rounded_rect(cr, nd->x, nd->y + 2.0, nd->w, nd->h, 8.0);
      cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.40);
      cairo_fill(cr);
    }

    rounded_rect(cr, nd->x, nd->y, nd->w, nd->h, 8.0);
    if (nd->highlight_kind == 1) {
      cairo_set_source_rgba(cr, 0.098, 0.110, 0.165, alpha);
    } else if (nd->highlight_kind == 2) {
      cairo_set_source_rgba(cr, 0.075, 0.084, 0.130, alpha);
    } else if (nd->highlight_kind == 3) {
      cairo_set_source_rgba(cr, 0.078, 0.088, 0.110, alpha);
    } else {
      double v = is_hov ? 0.092 : 0.066;
      cairo_set_source_rgba(cr, v, v + 0.005, v + 0.018, alpha);
    }
    cairo_fill_preserve(cr);

    double sw = (nd->highlight_kind == 1) ? 1.5 : (is_hov ? 1.2 : 1.0);
    if (nd->highlight_kind == 1) cairo_set_source_rgba(cr, 0.58, 0.62, 1.00, alpha);
    else if (nd->highlight_kind == 2) cairo_set_source_rgba(cr, 0.54, 0.58, 1.00, alpha * 0.62);
    else if (nd->highlight_kind == 3) cairo_set_source_rgba(cr, 0.80, 0.84, 0.90, alpha * 0.48);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (is_hov ? 0.19 : 0.085) * alpha);
    cairo_set_line_width(cr, sw);
    cairo_stroke(cr);

    set_dot_rgba(cr, nd->dot_color, alpha);
    cairo_arc(cr, nd->x + 14.0, nd->y + 19.0, 2.8, 0, 2.0 * M_PI);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, 0.94, 0.95, 0.97, alpha);
    draw_text_pango(cr, nd->title, nd->x + 24.0, nd->y + 10.0, "Adwaita Sans SemiBold 9.2", nd->w - 32);

    if (nd->highlight_kind == 1) cairo_set_source_rgba(cr, 0.62, 0.66, 1.00, alpha);
    else if (nd->highlight_kind == 2) cairo_set_source_rgba(cr, 0.54, 0.58, 1.00, alpha);
    else cairo_set_source_rgba(cr, 0.36, 0.39, 0.46, alpha);
    draw_text_pango(cr, nd->sub, nd->x + 24.0, nd->y + 30.0, "Adwaita Mono 7.6", nd->w - 32);
  }

  cairo_restore(cr);
}

static int32_t hit_test_node(double sx, double sy) {
  if (!G.cam_valid) return -1;
  double wx = G.cam_x + sx / G.cam_zoom;
  double wy = G.cam_y + sy / G.cam_zoom;
  for (size_t i = G.node_count; i > 0; i--) {
    MapNode *nd = &G.nodes[i - 1];
    if (wx >= nd->x && wx <= nd->x + nd->w && wy >= nd->y && wy <= nd->y + nd->h) {
      return nd->mod_id;
    }
  }
  return -1;
}

static void on_map_click_pressed(GtkGestureClick *gest, int n_press, double x, double y, gpointer ud) {
  (void)gest; (void)ud;
  if (n_press == 2) {
    int32_t mid = hit_test_node(x, y);
    if (mid >= 0) {
      grot_push_ev(GROT_EV_OPEN_FILE, mid, 0);
    } else {
      G.cam_user_adjusted = false;
      fit_map_camera();
      gtk_widget_queue_draw(G.map_area);
    }
  }
}

static void on_map_click_released(GtkGestureClick *gest, int n_press, double x, double y, gpointer ud) {
  (void)gest; (void)ud;
  if (G.dragged || n_press != 1) return;
  int32_t mid = hit_test_node(x, y);
  if (mid >= 0) grot_push_ev(GROT_EV_SELECT_MOD, mid, 0);
  else if (G.map_focus_id >= 0) grot_push_ev(GROT_EV_SELECT_ALL, 0, 0);
}

static void on_map_drag_begin(GtkGestureDrag *gest, double x, double y, gpointer ud) {
  (void)gest; (void)x; (void)y; (void)ud;
  if (!G.cam_valid) return;
  G.dragging = true;
  G.dragged = false;
  G.drag_cam_x = G.cam_x;
  G.drag_cam_y = G.cam_y;
}

static void on_map_drag_update(GtkGestureDrag *gest, double ox, double oy, gpointer ud) {
  (void)gest; (void)ud;
  if (!G.dragging) return;
  if (hypot(ox, oy) > 5.0) G.dragged = true;
  if (!G.dragged) return;
  G.cam_x = G.drag_cam_x - ox / G.cam_zoom;
  G.cam_y = G.drag_cam_y - oy / G.cam_zoom;
  G.cam_user_adjusted = true;
  gtk_widget_queue_draw(G.map_area);
}

static void on_map_drag_end(GtkGestureDrag *gest, double ox, double oy, gpointer ud) {
  (void)gest; (void)ox; (void)oy; (void)ud;
  G.dragging = false;
}

static void on_map_motion(GtkEventControllerMotion *ctrl, double x, double y, gpointer ud) {
  (void)ctrl; (void)ud;
  G.pointer_x = x;
  G.pointer_y = y;
  int32_t hit = hit_test_node(x, y);
  if (hit != G.hovered_mod_id) {
    G.hovered_mod_id = hit;
    gtk_widget_set_cursor_from_name(G.map_area, hit >= 0 ? "pointer" : "grab");
    gtk_widget_queue_draw(G.map_area);
  }
}

static gboolean on_map_scroll(GtkEventControllerScroll *ctrl, double dx, double dy, gpointer ud) {
  (void)dx; (void)ud;
  if (!G.cam_valid) fit_map_camera();
  if (!G.cam_valid || dy == 0.0) return TRUE;
  GdkScrollUnit unit = gtk_event_controller_scroll_get_unit(ctrl);
  double factor;
  if (unit == GDK_SCROLL_UNIT_SURFACE) {
    double step = -dy * 0.004;
    if (step > 0.15) step = 0.15;
    if (step < -0.15) step = -0.15;
    factor = exp(step);
  } else {
    double clamped = dy;
    if (clamped > 2.5) clamped = 2.5;
    if (clamped < -2.5) clamped = -2.5;
    factor = pow(1.08, -clamped);
  }
  double new_zoom = G.cam_zoom * factor;
  if (new_zoom < 0.22) new_zoom = 0.22;
  if (new_zoom > 2.50) new_zoom = 2.50;
  double wx = G.cam_x + G.pointer_x / G.cam_zoom;
  double wy = G.cam_y + G.pointer_y / G.cam_zoom;
  G.cam_zoom = new_zoom;
  G.cam_x = wx - G.pointer_x / G.cam_zoom;
  G.cam_y = wy - G.pointer_y / G.cam_zoom;
  G.cam_user_adjusted = true;
  gtk_widget_queue_draw(G.map_area);
  return TRUE;
}

GtkWidget *grot_gtk_build_map(void) {
  G.map_area = gtk_drawing_area_new();
  gtk_widget_set_hexpand(G.map_area, TRUE);
  gtk_widget_set_vexpand(G.map_area, TRUE);
  gtk_widget_set_cursor_from_name(G.map_area, "grab");
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(G.map_area), on_map_draw, NULL, NULL);
  g_signal_connect(G.map_area, "resize", G_CALLBACK(on_map_resize), NULL);

  GtkGesture *click = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 1);
  g_signal_connect(click, "pressed", G_CALLBACK(on_map_click_pressed), NULL);
  g_signal_connect(click, "released", G_CALLBACK(on_map_click_released), NULL);
  gtk_widget_add_controller(G.map_area, GTK_EVENT_CONTROLLER(click));

  GtkGesture *drag = gtk_gesture_drag_new();
  g_signal_connect(drag, "drag-begin", G_CALLBACK(on_map_drag_begin), NULL);
  g_signal_connect(drag, "drag-update", G_CALLBACK(on_map_drag_update), NULL);
  g_signal_connect(drag, "drag-end", G_CALLBACK(on_map_drag_end), NULL);
  gtk_widget_add_controller(G.map_area, GTK_EVENT_CONTROLLER(drag));

  GtkEventController *motion = gtk_event_controller_motion_new();
  g_signal_connect(motion, "motion", G_CALLBACK(on_map_motion), NULL);
  gtk_widget_add_controller(G.map_area, motion);

  GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  g_signal_connect(scroll, "scroll", G_CALLBACK(on_map_scroll), NULL);
  gtk_widget_add_controller(G.map_area, scroll);

  return G.map_area;
}

/* =========================================================================
 * System Map Scene Ingestion (`ui/ui.h`)
 * ========================================================================= */

static void clear_map_scene(void) {
  for (size_t i = 0; i < G.lane_count; i++) free(G.lanes[i].label);
  for (size_t i = 0; i < G.node_count; i++) {
    free(G.nodes[i].title);
    free(G.nodes[i].sub);
  }
  G.lane_count = 0;
  G.edge_count = 0;
  G.node_count = 0;
}

void grot_ui_map_begin(int32_t total_w, int32_t total_h, int32_t focus_mod_id) {
  clear_map_scene();
  G.map_w = total_w;
  G.map_h = total_h;
  G.map_focus_id = focus_mod_id;
  gtk_stack_set_visible_child_name(GTK_STACK(G.center_stack), "map");
}

void grot_ui_map_lane(int32_t x, int32_t y, int32_t w, int32_t h,
                      void *label_ptr, size_t label_len, int32_t active) {
  if (G.lane_count == G.lane_cap) {
    G.lane_cap = G.lane_cap ? G.lane_cap * 2 : 16;
    G.lanes = realloc(G.lanes, G.lane_cap * sizeof(MapLane));
  }
  G.lanes[G.lane_count++] = (MapLane){x, y, w, h, grot_dup_slice(label_ptr, label_len), active != 0};
}

void grot_ui_map_edge(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                      int32_t style, int32_t same_row) {
  if (G.edge_count == G.edge_cap) {
    G.edge_cap = G.edge_cap ? G.edge_cap * 2 : 64;
    G.edges = realloc(G.edges, G.edge_cap * sizeof(MapEdge));
  }
  G.edges[G.edge_count++] = (MapEdge){x1, y1, x2, y2, style, same_row != 0};
}

void grot_ui_map_node(int32_t mod_id, int32_t x, int32_t y, int32_t w, int32_t h,
                      void *title_ptr, size_t title_len,
                      void *sub_ptr, size_t sub_len,
                      int32_t dot_color, int32_t highlight_kind, int32_t dimmed) {
  if (G.node_count == G.node_cap) {
    G.node_cap = G.node_cap ? G.node_cap * 2 : 32;
    G.nodes = realloc(G.nodes, G.node_cap * sizeof(MapNode));
  }
  G.nodes[G.node_count++] = (MapNode){
      mod_id, x, y, w, h,
      grot_dup_slice(title_ptr, title_len),
      grot_dup_slice(sub_ptr, sub_len),
      dot_color, highlight_kind, dimmed != 0};
}

void grot_ui_map_end(void) {
  if (G.cam_key_w != G.map_w || G.cam_key_h != G.map_h) {
    G.cam_key_w = G.map_w;
    G.cam_key_h = G.map_h;
    G.cam_valid = false;
    G.cam_user_adjusted = false;
  }
  if (!G.cam_valid) fit_map_camera();
  gtk_widget_queue_draw(G.map_area);
}
