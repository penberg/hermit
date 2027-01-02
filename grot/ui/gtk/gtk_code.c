/*
 * Read-only Hermit source viewer with syntax highlighting and line gutter.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool is_kw(const char *w, size_t n) {
  static const char *const kws[] = {
      "fn", "struct", "enum", "effect", "interface", "spec", "prop", "import", "export",
      "const", "let", "var", "if", "else", "while", "match", "with", "return", "break",
      "continue", "as", "uses", "true", "false", "self", "Self", NULL};
  for (int i = 0; kws[i]; i++) {
    if (strlen(kws[i]) == n && memcmp(w, kws[i], n) == 0) return true;
  }
  return false;
}

static bool is_contract_kw(const char *w, size_t n) {
  static const char *const kws[] = {"requires", "ensures", "invariant", "old", "assert", NULL};
  for (int i = 0; kws[i]; i++) {
    if (strlen(kws[i]) == n && memcmp(w, kws[i], n) == 0) return true;
  }
  return false;
}

static bool is_prim_ty(const char *w, size_t n) {
  static const char *const tys[] = {
      "i8", "i16", "i32", "i64", "isize", "u8", "u16", "u32", "u64", "usize", "bool",
      "void", "Ref", "Mut", "Slice", "MutSlice", "Linear", "Free", "Eq", "Region", "Static", NULL};
  for (int i = 0; tys[i]; i++) {
    if (strlen(tys[i]) == n && memcmp(w, tys[i], n) == 0) return true;
  }
  return false;
}

static void init_code_tags(GtkTextBuffer *buf) {
  gtk_text_buffer_create_tag(buf, "kw", "foreground", "#a78bfa", NULL);
  gtk_text_buffer_create_tag(buf, "ct", "foreground", "#e2aa44", "weight", PANGO_WEIGHT_SEMIBOLD, NULL);
  gtk_text_buffer_create_tag(buf, "ty", "foreground", "#7dd3fc", NULL);
  gtk_text_buffer_create_tag(buf, "str", "foreground", "#6ee7b7", NULL);
  gtk_text_buffer_create_tag(buf, "num", "foreground", "#fdba74", NULL);
  gtk_text_buffer_create_tag(buf, "cmt", "foreground", "#565d6b", "style", PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(buf, "doc", "foreground", "#67e8f9", "style", PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(buf, "unsafe", "foreground", "#f06065", "weight", PANGO_WEIGHT_SEMIBOLD, NULL);
  gtk_text_buffer_create_tag(buf, "hl", "paragraph-background", "rgba(124,135,247,0.16)", NULL);
}

static void apply_hermit_highlighting(GtkTextBuffer *buf, int32_t hl_line) {
  GtkTextIter s, e;
  gtk_text_buffer_get_bounds(buf, &s, &e);
  gtk_text_buffer_remove_all_tags(buf, &s, &e);
  char *text = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
  size_t len = strlen(text);
  size_t i = 0;
  int char_off = 0;

  while (i < len) {
    unsigned char c = (unsigned char)text[i];
    if (c == '/' && i + 1 < len && text[i + 1] == '/') {
      bool is_doc = (i + 2 < len && (text[i + 2] == '/' || text[i + 2] == '!'));
      int c0 = char_off;
      while (i < len && text[i] != '\n') {
        if ((text[i] & 0xC0) != 0x80) char_off++;
        i++;
      }
      GtkTextIter a, b;
      gtk_text_buffer_get_iter_at_offset(buf, &a, c0);
      gtk_text_buffer_get_iter_at_offset(buf, &b, char_off);
      gtk_text_buffer_apply_tag_by_name(buf, is_doc ? "doc" : "cmt", &a, &b);
      continue;
    }
    if (c == '"' || c == '\'') {
      char q = (char)c;
      int c0 = char_off;
      i++; char_off++;
      while (i < len && text[i] != q) {
        if (text[i] == '\\' && i + 1 < len) { i++; char_off++; }
        if ((text[i] & 0xC0) != 0x80) char_off++;
        i++;
      }
      if (i < len) { i++; char_off++; }
      GtkTextIter a, b;
      gtk_text_buffer_get_iter_at_offset(buf, &a, c0);
      gtk_text_buffer_get_iter_at_offset(buf, &b, char_off);
      gtk_text_buffer_apply_tag_by_name(buf, "str", &a, &b);
      continue;
    }
    if (isdigit(c) && (i == 0 || (!isalnum((unsigned char)text[i - 1]) && text[i - 1] != '_'))) {
      int c0 = char_off;
      while (i < len && (isalnum((unsigned char)text[i]) || text[i] == '_')) { i++; char_off++; }
      GtkTextIter a, b;
      gtk_text_buffer_get_iter_at_offset(buf, &a, c0);
      gtk_text_buffer_get_iter_at_offset(buf, &b, char_off);
      gtk_text_buffer_apply_tag_by_name(buf, "num", &a, &b);
      continue;
    }
    if (isalpha(c) || c == '_') {
      size_t start = i;
      int c0 = char_off;
      while (i < len && (isalnum((unsigned char)text[i]) || text[i] == '_')) { i++; char_off++; }
      size_t wlen = i - start;
      const char *tag = NULL;
      if (wlen == 6 && memcmp(text + start, "unsafe", 6) == 0) tag = "unsafe";
      else if (is_contract_kw(text + start, wlen)) tag = "ct";
      else if (is_kw(text + start, wlen)) tag = "kw";
      else if (is_prim_ty(text + start, wlen) || isupper((unsigned char)text[start])) tag = "ty";
      if (tag) {
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_offset(buf, &a, c0);
        gtk_text_buffer_get_iter_at_offset(buf, &b, char_off);
        gtk_text_buffer_apply_tag_by_name(buf, tag, &a, &b);
      }
      continue;
    }
    if ((c & 0xC0) != 0x80) char_off++;
    i++;
  }
  g_free(text);

  if (hl_line > 0) {
    GtkTextIter ls, le;
    if (gtk_text_buffer_get_iter_at_line(buf, &ls, hl_line - 1)) {
      le = ls;
      if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);
      gtk_text_buffer_apply_tag_by_name(buf, "hl", &ls, &le);
    }
  }
}

static void on_gutter_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
  (void)area; (void)ud;
  cairo_set_source_rgb(cr, 0.039, 0.043, 0.055);
  cairo_paint(cr);
  if (!G.code_view || !G.code_buf) return;

  GdkRectangle vis;
  gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(G.code_view), &vis);
  GtkTextIter iter;
  gtk_text_view_get_line_at_y(GTK_TEXT_VIEW(G.code_view), &iter, vis.y, NULL);

  PangoLayout *ly = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string("Adwaita Mono 8.5");
  pango_layout_set_font_description(ly, fd);

  while (true) {
    int y = 0, lh = 0;
    gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(G.code_view), &iter, &y, &lh);
    int wy = y - vis.y;
    if (wy > height) break;
    int line_no = 1 + gtk_text_iter_get_line(&iter);
    char num[16];
    snprintf(num, sizeof(num), "%d", line_no);
    pango_layout_set_text(ly, num, -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(ly, &tw, &th);
    if (line_no == G.code_hl_line) cairo_set_source_rgb(cr, 0.88, 0.90, 0.96);
    else cairo_set_source_rgb(cr, 0.30, 0.33, 0.40);
    cairo_move_to(cr, width - tw - 12, wy + (lh - th) / 2);
    pango_cairo_show_layout(cr, ly);
    if (!gtk_text_iter_forward_line(&iter)) break;
  }

  pango_font_description_free(fd);
  g_object_unref(ly);
}

static void on_code_scroll_changed(GtkAdjustment *adj, gpointer ud) {
  (void)adj; (void)ud;
  if (G.code_gutter) gtk_widget_queue_draw(G.code_gutter);
}

GtkWidget *grot_gtk_build_code(void) {
  GtkWidget *code_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *code_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_add_css_class(code_bar, "grot-code-bar");

  GtkWidget *back_btn = gtk_button_new_with_label("← Map");
  gtk_widget_add_css_class(back_btn, "grot-btn");
  gtk_widget_add_css_class(back_btn, "flat");
  gtk_widget_set_valign(back_btn, GTK_ALIGN_CENTER);
  grot_connect_action_btn(back_btn, GROT_EV_BACK_TO_MAP, 0, 0);

  G.code_path_label = gtk_label_new("");
  gtk_widget_add_css_class(G.code_path_label, "mono");
  gtk_label_set_xalign(GTK_LABEL(G.code_path_label), 0.0f);
  gtk_widget_set_hexpand(G.code_path_label, TRUE);

  gtk_box_append(GTK_BOX(code_bar), back_btn);
  gtk_box_append(GTK_BOX(code_bar), G.code_path_label);
  gtk_box_append(GTK_BOX(code_vbox), code_bar);

  GtkWidget *code_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_vexpand(code_hbox, TRUE);
  G.code_gutter = gtk_drawing_area_new();
  gtk_widget_add_css_class(G.code_gutter, "grot-gutter");
  gtk_widget_set_size_request(G.code_gutter, 52, -1);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(G.code_gutter), on_gutter_draw, NULL, NULL);
  gtk_box_append(GTK_BOX(code_hbox), G.code_gutter);

  GtkWidget *code_scroll = gtk_scrolled_window_new();
  gtk_widget_set_hexpand(code_scroll, TRUE);
  gtk_widget_set_vexpand(code_scroll, TRUE);
  G.code_buf = gtk_text_buffer_new(NULL);
  init_code_tags(G.code_buf);

  G.code_view = gtk_text_view_new_with_buffer(G.code_buf);
  gtk_widget_add_css_class(G.code_view, "grot-code");
  gtk_text_view_set_editable(GTK_TEXT_VIEW(G.code_view), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(G.code_view), FALSE);
  gtk_text_view_set_monospace(GTK_TEXT_VIEW(G.code_view), TRUE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(G.code_view), 14);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(G.code_view), 20);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(G.code_view), 14);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(G.code_view), 40);
  gtk_text_view_set_pixels_above_lines(GTK_TEXT_VIEW(G.code_view), 2);
  gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(G.code_view), 2);

  GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(code_scroll));
  g_signal_connect(vadj, "value-changed", G_CALLBACK(on_code_scroll_changed), NULL);
  g_signal_connect(vadj, "changed", G_CALLBACK(on_code_scroll_changed), NULL);

  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(code_scroll), G.code_view);
  gtk_box_append(GTK_BOX(code_hbox), code_scroll);
  gtk_box_append(GTK_BOX(code_vbox), code_hbox);
  return code_vbox;
}

void grot_ui_code_show(int32_t mod_id,
                       void *path_ptr, size_t path_len,
                       void *source_ptr, size_t source_len,
                       int32_t hl_line) {
  char *path = grot_dup_slice(path_ptr, path_len);
  G.code_mod_id = mod_id;
  G.code_hl_line = hl_line;
  gtk_label_set_text(GTK_LABEL(G.code_path_label), path);
  free(path);

  const char *src = (const char *)source_ptr;
  gtk_text_buffer_set_text(G.code_buf, (src && source_len > 0) ? src : "", (int)source_len);
  apply_hermit_highlighting(G.code_buf, hl_line);

  gtk_stack_set_visible_child_name(GTK_STACK(G.center_stack), "code");
  gtk_widget_queue_draw(G.code_gutter);

  if (hl_line > 0) {
    GtkTextIter it;
    if (gtk_text_buffer_get_iter_at_line(G.code_buf, &it, hl_line - 1)) {
      gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(G.code_view), &it, 0.25, TRUE, 0.0, 0.35);
    }
  }
}
