/*
 * Left module rail for the Linux GTK4 frontend.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <ctype.h>
#include <stdlib.h>

GtkWidget *grot_gtk_build_rail(void) {
  GtkWidget *rail_scroll = gtk_scrolled_window_new();
  gtk_widget_add_css_class(rail_scroll, "grot-rail");
  gtk_widget_set_size_request(rail_scroll, 170, -1);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rail_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  G.rail_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_margin_top(G.rail_box, 10);
  gtk_widget_set_margin_bottom(G.rail_box, 20);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(rail_scroll), G.rail_box);
  return rail_scroll;
}

void grot_ui_rail_begin(int32_t map_all_active) {
  grot_clear_box(G.rail_box);
  GtkWidget *btn = gtk_button_new();
  gtk_widget_add_css_class(btn, "grot-row");
  if (map_all_active) gtk_widget_add_css_class(btn, "active");
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *ic = gtk_label_new("◈");
  gtk_widget_add_css_class(ic, "txt-dim");
  GtkWidget *lbl = gtk_label_new("System Map");
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_widget_set_hexpand(lbl, TRUE);
  gtk_box_append(GTK_BOX(row), ic);
  gtk_box_append(GTK_BOX(row), lbl);
  gtk_button_set_child(GTK_BUTTON(btn), row);
  grot_connect_action_btn(btn, GROT_EV_SELECT_ALL, 0, 0);
  gtk_box_append(GTK_BOX(G.rail_box), btn);
}

void grot_ui_rail_group(void *label_ptr, size_t label_len) {
  char *s = grot_dup_slice(label_ptr, label_len);
  for (char *p = s; *p; p++) *p = (char)toupper((unsigned char)*p);
  GtkWidget *lbl = gtk_label_new(s);
  gtk_widget_add_css_class(lbl, "grot-grp");
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_box_append(GTK_BOX(G.rail_box), lbl);
  free(s);
}

void grot_ui_rail_mod(int32_t mod_id, void *name_ptr, size_t name_len,
                      int32_t dot_color, int32_t active) {
  char *name = grot_dup_slice(name_ptr, name_len);
  GtkWidget *btn = gtk_button_new();
  gtk_widget_add_css_class(btn, "grot-row");
  if (active) gtk_widget_add_css_class(btn, "active");

  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *dot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(dot, "grot-dot");
  gtk_widget_add_css_class(dot, grot_dot_css_class(dot_color));
  gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);

  GtkWidget *lbl = gtk_label_new(name);
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(lbl, TRUE);

  gtk_box_append(GTK_BOX(row), dot);
  gtk_box_append(GTK_BOX(row), lbl);
  gtk_button_set_child(GTK_BUTTON(btn), row);
  grot_connect_action_btn(btn, GROT_EV_SELECT_MOD, mod_id, 0);
  gtk_box_append(GTK_BOX(G.rail_box), btn);
  free(name);
}

void grot_ui_rail_end(void) {}
