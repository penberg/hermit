/*
 * Right inspector plane for the Linux GTK4 + libadwaita frontend.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GtkWidget *grot_gtk_build_inspector(void) {
  GtkWidget *insp_scroll = gtk_scrolled_window_new();
  gtk_widget_add_css_class(insp_scroll, "grot-insp");
  gtk_widget_set_size_request(insp_scroll, 240, -1);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(insp_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  G.insp_body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_margin_start(G.insp_body, 18);
  gtk_widget_set_margin_end(G.insp_body, 18);
  gtk_widget_set_margin_top(G.insp_body, 18);
  gtk_widget_set_margin_bottom(G.insp_body, 28);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(insp_scroll), G.insp_body);
  return insp_scroll;
}

void grot_ui_insp_begin(void *title_ptr, size_t title_len,
                        void *sub_ptr, size_t sub_len,
                        int32_t action_kind, int32_t action_id,
                        void *action_lbl_ptr, size_t action_lbl_len) {
  grot_clear_box(G.insp_body);
  G.cur_pills_wrap = NULL;

  char *title = grot_dup_slice(title_ptr, title_len);
  char *sub = grot_dup_slice(sub_ptr, sub_len);
  char *albl = grot_dup_slice(action_lbl_ptr, action_lbl_len);

  GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_bottom(top, 4);

  GtkWidget *tl = gtk_label_new(title);
  gtk_widget_add_css_class(tl, "grot-insp-title");
  gtk_label_set_xalign(GTK_LABEL(tl), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(tl), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(top), tl);

  if (sub[0]) {
    GtkWidget *sl = gtk_label_new(sub);
    gtk_widget_add_css_class(sl, "txt-dim");
    gtk_widget_add_css_class(sl, "mono");
    gtk_box_append(GTK_BOX(top), sl);
  }

  GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(sp, TRUE);
  gtk_box_append(GTK_BOX(top), sp);

  if (albl[0] && action_kind != GROT_ACT_NONE) {
    GtkWidget *b = gtk_button_new_with_label(albl);
    gtk_widget_add_css_class(b, "grot-btn");
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    grot_connect_act_target(b, action_kind, action_id);
    gtk_box_append(GTK_BOX(top), b);
  }

  gtk_box_append(GTK_BOX(G.insp_body), top);
  free(title);
  free(sub);
  free(albl);
}

void grot_ui_insp_doc(void *text_ptr, size_t text_len) {
  char *s = grot_dup_slice(text_ptr, text_len);
  GtkWidget *lbl = gtk_label_new(s);
  gtk_widget_add_css_class(lbl, "grot-doc");
  gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_box_append(GTK_BOX(G.insp_body), lbl);
  free(s);
}

void grot_ui_insp_section(void *title_ptr, size_t title_len) {
  char *t = grot_dup_slice(title_ptr, title_len);
  for (char *p = t; *p; p++) *p = (char)toupper((unsigned char)*p);
  GtkWidget *lbl = gtk_label_new(t);
  gtk_widget_add_css_class(lbl, "grot-sec");
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_box_append(GTK_BOX(G.insp_body), lbl);
  free(t);
}

void grot_ui_insp_pills_begin(void) {
#if ADW_CHECK_VERSION(1, 7, 0)
  GtkWidget *wrap = adw_wrap_box_new();
  adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(wrap), 5);
  adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(wrap), 5);
#else
  GtkWidget *wrap = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(wrap), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(wrap), FALSE);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(wrap), 5);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(wrap), 5);
#endif
  gtk_box_append(GTK_BOX(G.insp_body), wrap);
  G.cur_pills_wrap = wrap;
}

void grot_ui_insp_pill(void *label_ptr, size_t label_len,
                       int32_t act_kind, int32_t act_id, int32_t color) {
  if (!G.cur_pills_wrap) return;
  char *lbl = grot_dup_slice(label_ptr, label_len);
  GtkWidget *w;
  if (act_kind != GROT_ACT_NONE) {
    w = gtk_button_new_with_label(lbl);
    gtk_widget_add_css_class(w, "grot-pill");
    if (color == GROT_DOT_BLUE) gtk_widget_add_css_class(w, "up");
    grot_connect_act_target(w, act_kind, act_id);
  } else {
    w = gtk_label_new(lbl);
    if (strcmp(lbl, "—") == 0) gtk_widget_add_css_class(w, "txt-dim");
    else gtk_widget_add_css_class(w, "grot-pill");
  }
#if ADW_CHECK_VERSION(1, 7, 0)
  adw_wrap_box_append(ADW_WRAP_BOX(G.cur_pills_wrap), w);
#else
  gtk_flow_box_append(GTK_FLOW_BOX(G.cur_pills_wrap), w);
#endif
  free(lbl);
}

void grot_ui_insp_pills_end(void) {
  G.cur_pills_wrap = NULL;
}

void grot_ui_insp_item(void *prefix_ptr, size_t prefix_len,
                       void *label_ptr, size_t label_len,
                       int32_t color, int32_t act_kind, int32_t act_id) {
  char *pfx = grot_dup_slice(prefix_ptr, prefix_len);
  char *lbl = grot_dup_slice(label_ptr, label_len);

  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *p = gtk_label_new(pfx);
  gtk_widget_add_css_class(p, grot_txt_css_class(color));
  GtkWidget *l = gtk_label_new(lbl);
  gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(l, TRUE);
  gtk_box_append(GTK_BOX(row), p);
  gtk_box_append(GTK_BOX(row), l);

  GtkWidget *btn = gtk_button_new();
  gtk_widget_add_css_class(btn, "grot-sym");
  gtk_button_set_child(GTK_BUTTON(btn), row);
  if (act_kind != GROT_ACT_NONE) grot_connect_act_target(btn, act_kind, act_id);
  gtk_box_append(GTK_BOX(G.insp_body), btn);

  free(pfx);
  free(lbl);
}

void grot_ui_insp_clause(void *prefix_ptr, size_t prefix_len,
                         void *expr_ptr, size_t expr_len, int32_t color) {
  char *p = grot_dup_slice(prefix_ptr, prefix_len);
  char *e = grot_dup_slice(expr_ptr, expr_len);
  size_t n = strlen(p) + strlen(e) + 4;
  char *full = malloc(n);
  snprintf(full, n, "%s %s", p, e);
  GtkWidget *lbl = gtk_label_new(full);
  gtk_widget_add_css_class(lbl, "grot-clause");
  if (color == GROT_DOT_GREEN) gtk_widget_add_css_class(lbl, "ensures");
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
  gtk_box_append(GTK_BOX(G.insp_body), lbl);
  free(full);
  free(p);
  free(e);
}

void grot_ui_insp_end(void) {}
