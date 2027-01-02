/*
 * Command palette modal (`Ctrl+K` / `/`) for the Linux GTK4 frontend.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <stdlib.h>

static void close_palette(void) {
  if (G.pal_win) gtk_widget_set_visible(G.pal_win, FALSE);
}

static void on_pal_row_clicked(GtkButton *btn, gpointer ud) {
  (void)btn;
  int idx = GPOINTER_TO_INT(ud);
  if (idx >= 0 && (size_t)idx < G.pal_count) {
    PaletteItem *it = &G.pal_items[idx];
    close_palette();
    grot_push_act_event(it->act_kind, it->act_id);
  }
}

static void render_palette_list(void) {
  grot_clear_box(G.pal_list);
  const char *q = gtk_editable_get_text(GTK_EDITABLE(G.pal_entry));
  G.pal_hit_count = 0;

  for (size_t i = 0; i < G.pal_count && G.pal_hit_count < 32; i++) {
    PaletteItem *it = &G.pal_items[i];
    if (grot_str_contains_ci(it->name, q) || grot_str_contains_ci(it->sub, q)) {
      G.pal_hits[G.pal_hit_count++] = (int)i;
    }
  }
  if (G.pal_sel >= (int)G.pal_hit_count) G.pal_sel = 0;

  if (G.pal_hit_count == 0) {
    GtkWidget *lbl = gtk_label_new("No matches");
    gtk_widget_add_css_class(lbl, "txt-dim");
    gtk_widget_set_margin_top(lbl, 22);
    gtk_widget_set_margin_bottom(lbl, 22);
    gtk_box_append(GTK_BOX(G.pal_list), lbl);
    return;
  }

  for (size_t h = 0; h < G.pal_hit_count; h++) {
    int idx = G.pal_hits[h];
    PaletteItem *it = &G.pal_items[idx];
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "grot-pal-row");
    if ((int)h == G.pal_sel) gtk_widget_add_css_class(btn, "active");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *tag = gtk_label_new(it->tag);
    gtk_widget_add_css_class(tag, "grot-kbd");
    GtkWidget *name = gtk_label_new(it->name);
    gtk_widget_add_css_class(name, "mono");
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_widget_set_hexpand(name, TRUE);
    GtkWidget *sub = gtk_label_new(it->sub);
    gtk_widget_add_css_class(sub, "txt-dim");
    gtk_widget_add_css_class(sub, "mono");

    gtk_box_append(GTK_BOX(row), tag);
    gtk_box_append(GTK_BOX(row), name);
    gtk_box_append(GTK_BOX(row), sub);
    gtk_button_set_child(GTK_BUTTON(btn), row);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_pal_row_clicked), GINT_TO_POINTER(idx));
    gtk_box_append(GTK_BOX(G.pal_list), btn);
  }
}

void grot_gtk_open_palette(void) {
  if (!G.pal_win) return;
  gtk_editable_set_text(GTK_EDITABLE(G.pal_entry), "");
  G.pal_sel = 0;
  render_palette_list();
  gtk_window_present(GTK_WINDOW(G.pal_win));
  gtk_widget_grab_focus(G.pal_entry);
}

static void on_pal_entry_changed(GtkEditable *e, gpointer ud) {
  (void)e; (void)ud;
  G.pal_sel = 0;
  render_palette_list();
}

static gboolean on_pal_key(GtkEventControllerKey *ctrl, guint keyval, guint keycode,
                           GdkModifierType state, gpointer ud) {
  (void)ctrl; (void)keycode; (void)state; (void)ud;
  if (keyval == GDK_KEY_Escape) { close_palette(); return TRUE; }
  if (keyval == GDK_KEY_Down) {
    if (G.pal_sel + 1 < (int)G.pal_hit_count) { G.pal_sel++; render_palette_list(); }
    return TRUE;
  }
  if (keyval == GDK_KEY_Up) {
    if (G.pal_sel > 0) { G.pal_sel--; render_palette_list(); }
    return TRUE;
  }
  if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
    if (G.pal_sel >= 0 && (size_t)G.pal_sel < G.pal_hit_count) {
      int idx = G.pal_hits[G.pal_sel];
      PaletteItem *it = &G.pal_items[idx];
      close_palette();
      grot_push_act_event(it->act_kind, it->act_id);
    }
    return TRUE;
  }
  return FALSE;
}

void grot_gtk_build_palette(GtkWidget *parent_window) {
  G.pal_win = gtk_window_new();
  gtk_window_set_transient_for(GTK_WINDOW(G.pal_win), GTK_WINDOW(parent_window));
  gtk_window_set_modal(GTK_WINDOW(G.pal_win), TRUE);
  gtk_window_set_decorated(GTK_WINDOW(G.pal_win), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(G.pal_win), 520, 390);
  gtk_widget_add_css_class(G.pal_win, "grot-pal");
  GtkWidget *pal_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child(GTK_WINDOW(G.pal_win), pal_box);

  G.pal_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(G.pal_entry), "Jump to module, type, or function…");
  gtk_widget_add_css_class(G.pal_entry, "grot-pal-in");
  g_signal_connect(G.pal_entry, "changed", G_CALLBACK(on_pal_entry_changed), NULL);
  GtkEventController *pkeys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(pkeys, GTK_PHASE_CAPTURE);
  g_signal_connect(pkeys, "key-pressed", G_CALLBACK(on_pal_key), NULL);
  gtk_widget_add_controller(G.pal_win, pkeys);
  gtk_box_append(GTK_BOX(pal_box), G.pal_entry);

  GtkWidget *pal_scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(pal_scroll, TRUE);
  G.pal_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pal_scroll), G.pal_list);
  gtk_box_append(GTK_BOX(pal_box), pal_scroll);
}

void grot_ui_palette_begin(void) {
  for (size_t i = 0; i < G.pal_count; i++) {
    free(G.pal_items[i].tag);
    free(G.pal_items[i].name);
    free(G.pal_items[i].sub);
  }
  G.pal_count = 0;
}

void grot_ui_palette_item(void *tag_ptr, size_t tag_len,
                          void *name_ptr, size_t name_len,
                          void *sub_ptr, size_t sub_len,
                          int32_t act_kind, int32_t act_id) {
  if (G.pal_count == G.pal_cap) {
    G.pal_cap = G.pal_cap ? G.pal_cap * 2 : 128;
    G.pal_items = realloc(G.pal_items, G.pal_cap * sizeof(PaletteItem));
    G.pal_hits = realloc(G.pal_hits, G.pal_cap * sizeof(int));
  }
  G.pal_items[G.pal_count++] = (PaletteItem){
      grot_dup_slice(tag_ptr, tag_len),
      grot_dup_slice(name_ptr, name_len),
      grot_dup_slice(sub_ptr, sub_len),
      act_kind, act_id};
}

void grot_ui_palette_end(void) {}
