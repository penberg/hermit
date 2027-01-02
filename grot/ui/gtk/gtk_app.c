/*
 * Main GTK4 + libadwaita application shell, title bar, split panes,
 * CSS theme, event queue, and lifecycle entry points for grot.
 */

#define _POSIX_C_SOURCE 200809L
#include "gtk_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GtkApp G;

/* =========================================================================
 * Utilities & Event Queue
 * ========================================================================= */

char *grot_dup_slice(const void *ptr, size_t len) {
  char *s = malloc(len + 1);
  if (!s) abort();
  if (ptr && len > 0) memcpy(s, ptr, len);
  s[len] = '\0';
  return s;
}

bool grot_str_contains_ci(const char *hay, const char *needle) {
  if (!needle || !needle[0]) return true;
  if (!hay) return false;
  size_t nn = strlen(needle);
  for (const char *p = hay; *p; p++) {
    size_t i = 0;
    while (i < nn && p[i] &&
           tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
      i++;
    }
    if (i == nn) return true;
  }
  return false;
}

void grot_push_event(int32_t kind, int32_t arg0, int32_t arg1, const char *text, size_t len) {
  int next = (G.q_tail + 1) % 64;
  if (next == G.q_head) return;
  QueuedEvent *e = &G.queue[G.q_tail];
  e->kind = kind;
  e->arg0 = arg0;
  e->arg1 = arg1;
  e->text = text ? grot_dup_slice(text, len) : NULL;
  e->text_len = text ? len : 0;
  G.q_tail = next;
}

void grot_push_ev(int32_t kind, int32_t arg0, int32_t arg1) {
  grot_push_event(kind, arg0, arg1, NULL, 0);
}

void grot_push_act_event(int32_t act_kind, int32_t act_id) {
  if (act_kind == GROT_ACT_MOD) grot_push_ev(GROT_EV_SELECT_MOD, act_id, 0);
  else if (act_kind == GROT_ACT_TYPE) grot_push_ev(GROT_EV_OPEN_TYPE, act_id, 0);
  else if (act_kind == GROT_ACT_FN) grot_push_ev(GROT_EV_OPEN_FN, act_id, 0);
  else if (act_kind == GROT_ACT_FILE) grot_push_ev(GROT_EV_OPEN_FILE, act_id, 0);
}

void grot_clear_box(GtkWidget *box) {
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(box)) != NULL) {
    gtk_box_remove(GTK_BOX(box), child);
  }
}

const char *grot_dot_css_class(int32_t color) {
  switch (color) {
    case GROT_DOT_GREEN:  return "dot-green";
    case GROT_DOT_RED:    return "dot-red";
    case GROT_DOT_AMBER:  return "dot-amber";
    case GROT_DOT_PURPLE: return "dot-purple";
    case GROT_DOT_BLUE:   return "dot-blue";
    default:              return "dot-dim";
  }
}

const char *grot_txt_css_class(int32_t color) {
  switch (color) {
    case GROT_DOT_GREEN:  return "txt-green";
    case GROT_DOT_RED:    return "txt-red";
    case GROT_DOT_AMBER:  return "txt-amber";
    case GROT_DOT_PURPLE: return "txt-purple";
    case GROT_DOT_BLUE:   return "txt-blue";
    default:              return "txt-dim";
  }
}

/* =========================================================================
 * Obsidian Dark CSS Theme
 * ========================================================================= */

static const char *CSS_GROT =
  "window.grot-win { background-color: #08090b; color: #eceef2; font-family: 'Adwaita Sans', 'Inter', sans-serif; font-size: 13px; }\n"
  "window.grot-win:backdrop { background-color: #08090b; }\n"

  /* Title bar */
  ".grot-titlebar { background-color: #0b0c0f; border-bottom: 1px solid rgba(255,255,255,0.065); min-height: 38px; padding: 0 8px 0 11px; }\n"
  ".grot-titlebar:backdrop { background-color: #090a0d; }\n"
  ".grot-logo { background: linear-gradient(145deg, #7c87f7 0%, #505bc9 100%); color: #ffffff; border-radius: 5px; font-weight: 800; font-size: 10.5px; min-width: 19px; min-height: 19px; padding: 0 6px; margin-right: 5px; box-shadow: inset 0 1px 0 rgba(255,255,255,0.22); }\n"
  "menubutton.grot-mbtn { margin: 0; padding: 0; }\n"
  "menubutton.grot-mbtn > button { all: unset; padding: 4px 8px; border-radius: 5px; color: #9ea4b0; font-size: 12px; font-weight: 500; transition: background-color 100ms ease, color 100ms ease; }\n"
  "menubutton.grot-mbtn > button:hover, menubutton.grot-mbtn > button:checked { background-color: rgba(255,255,255,0.075); color: #f4f6f9; }\n"
  "button.grot-cmd { all: unset; background-color: #13151b; color: #969ca8; border: 1px solid rgba(255,255,255,0.075); border-radius: 6px; padding: 3px 12px; min-height: 22px; min-width: 280px; font-size: 12px; transition: background-color 100ms ease, border-color 100ms ease, color 100ms ease; }\n"
  "button.grot-cmd:hover { background-color: #181b23; border-color: rgba(255,255,255,0.14); color: #f4f6f9; }\n"
  ".grot-titlebar windowcontrols { border-spacing: 2px; padding: 0; margin: 0; }\n"
  ".grot-titlebar windowcontrols > button { all: unset; min-width: 26px; min-height: 26px; border-radius: 6px; color: #8c929e; transition: background-color 100ms ease, color 100ms ease; }\n"
  ".grot-titlebar windowcontrols > button > image { -gtk-icon-size: 14px; }\n"
  ".grot-titlebar windowcontrols > button:hover { background-color: rgba(255,255,255,0.08); color: #f4f6f9; }\n"
  ".grot-titlebar windowcontrols > button.close:hover { background-color: rgba(229,72,77,0.88); color: #ffffff; }\n"

  /* Menu popover */
  "popover.grot-menu > contents { background-color: #13151b; color: #e6e8ec; border: 1px solid rgba(255,255,255,0.11); border-radius: 9px; padding: 5px; box-shadow: 0 16px 40px rgba(0,0,0,0.65); }\n"
  "button.grot-mitem { all: unset; padding: 6px 10px; border-radius: 6px; color: #d5d9e2; font-size: 12px; transition: background-color 90ms ease, color 90ms ease; }\n"
  "button.grot-mitem:hover { background-color: rgba(94,106,210,0.28); color: #ffffff; }\n"
  ".grot-msep { background-color: rgba(255,255,255,0.075); min-height: 1px; margin: 4px 6px; }\n"
  ".grot-maccel { font-family: 'Adwaita Mono', monospace; font-size: 10.5px; color: #676d79; margin-left: 24px; }\n"

  /* Hairline split panes */
  "paned.grot-paned > separator { background-color: rgba(255,255,255,0.065); min-width: 1px; min-height: 1px; transition: background-color 120ms ease; }\n"
  "paned.grot-paned > separator:hover { background-color: rgba(124,135,247,0.50); }\n"

  /* Three quiet vertical planes */
  ".grot-rail { background-color: #0d0e12; }\n"
  ".grot-insp { background-color: #0d0e12; }\n"
  ".grot-code-bar { background-color: #0d0e12; border-bottom: 1px solid rgba(255,255,255,0.065); min-height: 36px; padding: 0 14px; }\n"

  /* Buttons & badges */
  "button.grot-btn { all: unset; padding: 4px 9px; border-radius: 5px; color: #8c929e; font-size: 11.5px; font-weight: 500; border: 1px solid rgba(255,255,255,0.08); transition: background-color 100ms ease, color 100ms ease, border-color 100ms ease; }\n"
  "button.grot-btn:hover { background-color: rgba(255,255,255,0.06); color: #f1f3f6; border-color: rgba(255,255,255,0.16); }\n"
  "button.grot-btn.flat { border-color: transparent; }\n"
  "button.grot-btn.accent { background-color: rgba(124,135,247,0.18); color: #c4cbff; border-color: rgba(124,135,247,0.34); }\n"
  "button.grot-btn.accent:hover { background-color: rgba(124,135,247,0.30); color: #ffffff; }\n"
  ".grot-kbd { font-family: 'Adwaita Mono', monospace; font-size: 10px; color: #676d79; border: 1px solid rgba(255,255,255,0.08); border-radius: 4px; padding: 1px 5px; }\n"

  /* Rail & inspector rows */
  ".grot-grp { color: #525866; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; padding: 14px 10px 4px 10px; }\n"
  "button.grot-row { all: unset; padding: 5px 8px; margin: 1px 4px; border-radius: 6px; color: #8c929e; font-size: 12.5px; transition: background-color 90ms ease, color 90ms ease; }\n"
  "button.grot-row:hover { background-color: rgba(255,255,255,0.05); color: #f1f3f6; }\n"
  "button.grot-row.active { background-color: rgba(124,135,247,0.14); color: #ffffff; font-weight: 500; }\n"
  "button.grot-sym { all: unset; padding: 4px 6px; border-radius: 5px; color: #9ea4b0; font-family: 'Adwaita Mono', monospace; font-size: 11.5px; transition: background-color 90ms ease, color 90ms ease; }\n"
  "button.grot-sym:hover { background-color: rgba(255,255,255,0.05); color: #ffffff; }\n"

  /* Dots & semantic colors */
  ".grot-dot { min-width: 6px; min-height: 6px; border-radius: 99px; }\n"
  ".dot-dim { background-color: #525866; }\n"
  ".dot-green { background-color: #38b279; }\n"
  ".dot-red { background-color: #e55358; }\n"
  ".dot-amber { background-color: #e2aa44; }\n"
  ".dot-purple { background-color: #a78bfa; }\n"
  ".dot-blue { background-color: #7c87f7; }\n"
  ".txt-dim { color: #525866; }\n"
  ".txt-muted { color: #8a909e; }\n"
  ".txt-green { color: #38b279; }\n"
  ".txt-red { color: #e55358; }\n"
  ".txt-amber { color: #e2aa44; }\n"
  ".txt-purple { color: #b197fc; }\n"
  ".txt-blue { color: #8b95ff; }\n"
  ".mono { font-family: 'Adwaita Mono', monospace; font-size: 11.5px; }\n"

  /* Inspector content */
  ".grot-insp-title { font-family: 'Adwaita Mono', monospace; font-weight: 600; font-size: 13.5px; color: #f1f3f6; }\n"
  ".grot-doc { color: #8a909e; font-size: 12px; margin-top: 2px; }\n"
  ".grot-sec { color: #525866; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; margin-top: 14px; margin-bottom: 6px; }\n"
  "button.grot-pill, label.grot-pill { all: unset; background-color: #14161d; color: #bcc2ce; border: 1px solid rgba(255,255,255,0.075); border-radius: 5px; padding: 2px 7px; font-family: 'Adwaita Mono', monospace; font-size: 11px; transition: background-color 90ms ease, border-color 90ms ease, color 90ms ease; }\n"
  "button.grot-pill:hover { background-color: #1c202a; border-color: rgba(255,255,255,0.18); color: #ffffff; }\n"
  "button.grot-pill.up { color: #9aa3ff; border-color: rgba(124,135,247,0.25); background-color: rgba(124,135,247,0.09); }\n"
  "button.grot-pill.up:hover { background-color: rgba(124,135,247,0.20); border-color: rgba(124,135,247,0.42); color: #ffffff; }\n"
  ".grot-clause { background-color: rgba(226,170,68,0.09); color: #e2aa44; border: 1px solid rgba(226,170,68,0.16); border-radius: 6px; padding: 5px 8px; font-family: 'Adwaita Mono', monospace; font-size: 11px; margin-bottom: 4px; }\n"
  ".grot-clause.ensures { background-color: rgba(56,178,121,0.09); color: #38b279; border-color: rgba(56,178,121,0.18); }\n"

  /* Code viewer */
  "textview.grot-code { background-color: #08090b; color: #e6e8ec; font-family: 'Adwaita Mono', monospace; font-size: 13px; }\n"
  "textview.grot-code text { background-color: #08090b; color: #e6e8ec; }\n"
  ".grot-gutter { background-color: #0a0b0e; border-right: 1px solid rgba(255,255,255,0.055); }\n"

  /* Ultra-thin scrollbars */
  "scrollbar { background: transparent; border: none; }\n"
  "scrollbar slider { min-width: 4px; min-height: 4px; border-radius: 99px; background-color: rgba(255,255,255,0.11); margin: 2px; }\n"
  "scrollbar slider:hover { background-color: rgba(255,255,255,0.24); }\n"

  /* Command palette */
  "window.grot-pal { background-color: #111319; border-radius: 11px; border: 1px solid rgba(255,255,255,0.13); box-shadow: 0 24px 64px rgba(0,0,0,0.75); }\n"
  "entry.grot-pal-in { all: unset; background: transparent; color: #f7f8f8; border-bottom: 1px solid rgba(255,255,255,0.08); padding: 13px 16px; font-size: 14px; }\n"
  "button.grot-pal-row { all: unset; padding: 8px 14px; border-bottom: 1px solid rgba(255,255,255,0.045); transition: background-color 80ms ease; }\n"
  "button.grot-pal-row:hover, button.grot-pal-row.active { background-color: rgba(124,135,247,0.16); }\n";

/* =========================================================================
 * Common Action Callbacks & Shortcuts
 * ========================================================================= */

typedef struct {
  int32_t kind;
  int32_t arg0;
  int32_t arg1;
} BtnAction;

static void free_btn_action(gpointer data, GClosure *closure) {
  (void)closure;
  g_free(data);
}

static void on_action_btn_clicked(GtkButton *btn, gpointer ud) {
  (void)btn;
  BtnAction *a = (BtnAction *)ud;
  if (a) grot_push_ev(a->kind, a->arg0, a->arg1);
}

void grot_connect_action_btn(GtkWidget *btn, int32_t kind, int32_t arg0, int32_t arg1) {
  BtnAction *a = g_new(BtnAction, 1);
  a->kind = kind;
  a->arg0 = arg0;
  a->arg1 = arg1;
  g_signal_connect_data(btn, "clicked", G_CALLBACK(on_action_btn_clicked), a,
                        free_btn_action, 0);
}

static void on_act_target_clicked(GtkButton *btn, gpointer ud) {
  (void)btn;
  BtnAction *a = (BtnAction *)ud;
  if (a) grot_push_act_event(a->kind, a->arg0);
}

void grot_connect_act_target(GtkWidget *btn, int32_t act_kind, int32_t act_id) {
  BtnAction *a = g_new(BtnAction, 1);
  a->kind = act_kind;
  a->arg0 = act_id;
  a->arg1 = 0;
  g_signal_connect_data(btn, "clicked", G_CALLBACK(on_act_target_clicked), a,
                        free_btn_action, 0);
}

/* =========================================================================
 * Open Folder Dialog
 * ========================================================================= */

static void on_folder_chosen(GObject *src, GAsyncResult *res, gpointer ud) {
  (void)ud;
  GError *err = NULL;
  GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, &err);
  if (folder) {
    char *path = g_file_get_path(folder);
    if (path) {
      grot_push_event(GROT_EV_OPEN_FOLDER, 0, 0, path, strlen(path));
      g_free(path);
    }
    g_object_unref(folder);
  }
  if (err) g_error_free(err);
}

static void trigger_open_folder(void) {
  GtkFileDialog *dlg = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dlg, "Open Hermit Folder");
  gtk_file_dialog_select_folder(dlg, GTK_WINDOW(G.window), NULL, on_folder_chosen, NULL);
  g_object_unref(dlg);
}

static void on_open_palette_clicked(GtkButton *b, gpointer ud) {
  (void)b; (void)ud;
  grot_gtk_open_palette();
}

static gboolean on_window_close(GtkWindow *win, gpointer ud) {
  (void)win; (void)ud;
  G.quit_requested = true;
  grot_push_ev(GROT_EV_QUIT, 0, 0);
  return TRUE;
}

static gboolean on_global_key(GtkEventControllerKey *ctrl, guint keyval, guint keycode,
                              GdkModifierType state, gpointer ud) {
  (void)ctrl; (void)keycode; (void)ud;
  bool mod = (state & (GDK_CONTROL_MASK | GDK_META_MASK)) != 0;
  if (mod && (keyval == GDK_KEY_k || keyval == GDK_KEY_K)) { grot_gtk_open_palette(); return TRUE; }
  if (mod && (keyval == GDK_KEY_o || keyval == GDK_KEY_O)) { trigger_open_folder(); return TRUE; }
  if (mod && (keyval == GDK_KEY_r || keyval == GDK_KEY_R)) { grot_push_ev(GROT_EV_RELOAD_WS, 0, 0); return TRUE; }
  if (mod && (keyval == GDK_KEY_q || keyval == GDK_KEY_Q)) {
    G.quit_requested = true;
    grot_push_ev(GROT_EV_QUIT, 0, 0);
    return TRUE;
  }
  if (keyval == GDK_KEY_Escape) {
    if (strcmp(gtk_stack_get_visible_child_name(GTK_STACK(G.center_stack)), "code") == 0) {
      grot_push_ev(GROT_EV_BACK_TO_MAP, 0, 0);
      return TRUE;
    }
    if (G.map_focus_id >= 0) {
      grot_push_ev(GROT_EV_SELECT_ALL, 0, 0);
      return TRUE;
    }
  }
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(G.window));
  bool in_text = focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus));
  if (!in_text && keyval == GDK_KEY_slash) { grot_gtk_open_palette(); return TRUE; }
  return FALSE;
}

/* =========================================================================
 * Minimal Dark Title Bar (`G` · `File` | `⌕ workspace ⌘K` | window controls)
 * ========================================================================= */

typedef enum {
  MENU_OPEN_FOLDER = 0,
  MENU_RELOAD,
  MENU_QUIT,
} MenuAct;

typedef struct {
  GtkWidget *popover;
  MenuAct act;
} MenuData;

static void free_menu_data(gpointer data, GClosure *closure) {
  (void)closure;
  g_free(data);
}

static void on_menu_clicked(GtkButton *btn, gpointer ud) {
  (void)btn;
  MenuData *d = (MenuData *)ud;
  if (!d) return;
  if (d->popover) gtk_popover_popdown(GTK_POPOVER(d->popover));
  switch (d->act) {
    case MENU_OPEN_FOLDER: trigger_open_folder(); break;
    case MENU_RELOAD:      grot_push_ev(GROT_EV_RELOAD_WS, 0, 0); break;
    case MENU_QUIT:
      G.quit_requested = true;
      grot_push_ev(GROT_EV_QUIT, 0, 0);
      break;
  }
}

static void add_file_item(GtkWidget *box, GtkWidget *pop, const char *label,
                          const char *accel, MenuAct act) {
  GtkWidget *btn = gtk_button_new();
  gtk_widget_add_css_class(btn, "grot-mitem");
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *lbl = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
  gtk_widget_set_hexpand(lbl, TRUE);
  gtk_box_append(GTK_BOX(row), lbl);
  if (accel && accel[0]) {
    GtkWidget *acc = gtk_label_new(accel);
    gtk_widget_add_css_class(acc, "grot-maccel");
    gtk_box_append(GTK_BOX(row), acc);
  }
  gtk_button_set_child(GTK_BUTTON(btn), row);
  MenuData *d = g_new(MenuData, 1);
  d->popover = pop;
  d->act = act;
  g_signal_connect_data(btn, "clicked", G_CALLBACK(on_menu_clicked), d, free_menu_data, 0);
  gtk_box_append(GTK_BOX(box), btn);
}

static GtkWidget *build_titlebar(const char *proj_title) {
  GtkWidget *handle = gtk_window_handle_new();
  GtkWidget *bar = gtk_center_box_new();
  gtk_widget_add_css_class(bar, "grot-titlebar");
  gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), bar);

  /* Left: G logo + File menu */
  GtkWidget *left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_widget_set_valign(left, GTK_ALIGN_CENTER);

  GtkWidget *logo = gtk_label_new("G");
  gtk_widget_add_css_class(logo, "grot-logo");
  gtk_widget_set_valign(logo, GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(left), logo);

  GtkWidget *file_mb = gtk_menu_button_new();
  gtk_menu_button_set_child(GTK_MENU_BUTTON(file_mb), gtk_label_new("File"));
  gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(file_mb), FALSE);
  gtk_widget_add_css_class(file_mb, "grot-mbtn");
  gtk_widget_set_valign(file_mb, GTK_ALIGN_CENTER);

  GtkWidget *pop = gtk_popover_new();
  gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
  gtk_widget_add_css_class(pop, "grot-menu");
  GtkWidget *fbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_size_request(fbox, 210, -1);
  add_file_item(fbox, pop, "Open Folder…", "Ctrl+O", MENU_OPEN_FOLDER);
  add_file_item(fbox, pop, "Reload", "Ctrl+R", MENU_RELOAD);
  GtkWidget *sep = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(sep, "grot-msep");
  gtk_box_append(GTK_BOX(fbox), sep);
  add_file_item(fbox, pop, "Quit", "Ctrl+Q", MENU_QUIT);
  gtk_popover_set_child(GTK_POPOVER(pop), fbox);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(file_mb), pop);
  gtk_box_append(GTK_BOX(left), file_mb);

  gtk_center_box_set_start_widget(GTK_CENTER_BOX(bar), left);

  /* Center: quiet Command Center pill */
  GtkWidget *cmd_btn = gtk_button_new();
  gtk_widget_add_css_class(cmd_btn, "grot-cmd");
  gtk_widget_set_valign(cmd_btn, GTK_ALIGN_CENTER);
  GtkWidget *cmd_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(cmd_row, GTK_ALIGN_CENTER);
  GtkWidget *sicon = gtk_label_new("⌕");
  gtk_widget_add_css_class(sicon, "txt-dim");
  G.cmd_center_label = gtk_label_new(proj_title[0] ? proj_title : "workspace");
  gtk_label_set_ellipsize(GTK_LABEL(G.cmd_center_label), PANGO_ELLIPSIZE_END);
  GtkWidget *ckbd = gtk_label_new("⌘K");
  gtk_widget_add_css_class(ckbd, "grot-kbd");
  gtk_box_append(GTK_BOX(cmd_row), sicon);
  gtk_box_append(GTK_BOX(cmd_row), G.cmd_center_label);
  gtk_box_append(GTK_BOX(cmd_row), ckbd);
  gtk_button_set_child(GTK_BUTTON(cmd_btn), cmd_row);
  g_signal_connect(cmd_btn, "clicked", G_CALLBACK(on_open_palette_clicked), NULL);
  gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar), cmd_btn);

  /* Right: native window controls */
  GtkWidget *wctrl = gtk_window_controls_new(GTK_PACK_END);
  gtk_widget_set_valign(wctrl, GTK_ALIGN_CENTER);
  gtk_center_box_set_end_widget(GTK_CENTER_BOX(bar), wctrl);

  return handle;
}

static gboolean on_inner_paned_tick(GtkWidget *w, GdkFrameClock *clock, gpointer ud) {
  (void)clock; (void)ud;
  if (G.inner_paned_initialized) return G_SOURCE_REMOVE;
  int iw = gtk_widget_get_width(w);
  if (iw < 600) return G_SOURCE_CONTINUE;
  G.inner_paned_initialized = true;
  int target = iw - 296;
  if (target < 420) target = 420;
  gtk_paned_set_position(GTK_PANED(w), target);
  return G_SOURCE_REMOVE;
}

/* =========================================================================
 * Public UI Bridge Lifecycle & Event API (`ui/ui.h`)
 * ========================================================================= */

int32_t grot_ui_init(void *title_ptr, size_t title_len) {
  memset(&G, 0, sizeof(G));
  G.hovered_mod_id = -1;
  G.map_focus_id = -1;
  G.code_mod_id = -1;
  G.cam_zoom = 1.0;

  if (!gtk_init_check()) return 0;
  adw_init();

  AdwStyleManager *sm = adw_style_manager_get_default();
  if (sm) adw_style_manager_set_color_scheme(sm, ADW_COLOR_SCHEME_FORCE_DARK);

  GtkSettings *settings = gtk_settings_get_default();
  if (settings) g_object_set(settings, "gtk-hint-font-metrics", TRUE, NULL);

  G.css = gtk_css_provider_new();
  gtk_css_provider_load_from_string(G.css, CSS_GROT);
  gtk_style_context_add_provider_for_display(
      gdk_display_get_default(), GTK_STYLE_PROVIDER(G.css),
      GTK_STYLE_PROVIDER_PRIORITY_USER);

  char *title = grot_dup_slice(title_ptr, title_len);
  G.window = gtk_window_new();
  gtk_widget_add_css_class(G.window, "grot-win");
  char wtitle[256];
  snprintf(wtitle, sizeof(wtitle), "%s — grot", title[0] ? title : "workspace");
  gtk_window_set_title(GTK_WINDOW(G.window), wtitle);
  gtk_window_set_default_size(GTK_WINDOW(G.window), 1440, 880);
  gtk_window_set_titlebar(GTK_WINDOW(G.window), build_titlebar(title));
  g_signal_connect(G.window, "close-request", G_CALLBACK(on_window_close), NULL);

  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed", G_CALLBACK(on_global_key), NULL);
  gtk_widget_add_controller(G.window, keys);

  /* Quiet 3-column split: Rail (212px) | Map/Code | Inspector (296px) */
  GtkWidget *outer = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class(outer, "grot-paned");
  gtk_paned_set_resize_start_child(GTK_PANED(outer), FALSE);
  gtk_paned_set_shrink_start_child(GTK_PANED(outer), FALSE);
  gtk_paned_set_position(GTK_PANED(outer), 212);
  gtk_window_set_child(GTK_WINDOW(G.window), outer);

  GtkWidget *inner = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class(inner, "grot-paned");
  gtk_paned_set_resize_end_child(GTK_PANED(inner), FALSE);
  gtk_paned_set_shrink_end_child(GTK_PANED(inner), FALSE);
  gtk_paned_set_position(GTK_PANED(inner), 920);
  gtk_paned_set_end_child(GTK_PANED(outer), inner);
  G.inner_paned = inner;
  G.inner_paned_initialized = false;
  gtk_widget_add_tick_callback(inner, on_inner_paned_tick, NULL, NULL);

  gtk_paned_set_start_child(GTK_PANED(outer), grot_gtk_build_rail());

  G.center_stack = gtk_stack_new();
  gtk_widget_set_size_request(G.center_stack, 420, -1);
  gtk_paned_set_start_child(GTK_PANED(inner), G.center_stack);
  gtk_stack_add_named(GTK_STACK(G.center_stack), grot_gtk_build_map(), "map");
  gtk_stack_add_named(GTK_STACK(G.center_stack), grot_gtk_build_code(), "code");

  gtk_paned_set_end_child(GTK_PANED(inner), grot_gtk_build_inspector());

  grot_gtk_build_palette(G.window);

  gtk_window_present(GTK_WINDOW(G.window));
  free(title);
  return 1;
}

void grot_ui_set_title(void *title_ptr, size_t title_len) {
  char *t = grot_dup_slice(title_ptr, title_len);
  char wtitle[256];
  snprintf(wtitle, sizeof(wtitle), "%s — grot", t[0] ? t : "workspace");
  gtk_window_set_title(GTK_WINDOW(G.window), wtitle);
  if (G.cmd_center_label) gtk_label_set_text(GTK_LABEL(G.cmd_center_label), t[0] ? t : "workspace");
  grot_gtk_reset_map_camera();
  free(t);
}

void grot_ui_frame_begin(void) {}
void grot_ui_frame_end(void) {}

void grot_ui_shutdown(void) {
  free(G.cur_ev.text);
  G.cur_ev.text = NULL;
  if (G.pal_win) gtk_window_destroy(GTK_WINDOW(G.pal_win));
  if (G.window) gtk_window_destroy(GTK_WINDOW(G.window));
}

int32_t grot_ui_poll_event(void) {
  free(G.cur_ev.text);
  memset(&G.cur_ev, 0, sizeof(G.cur_ev));
  while (G.q_head == G.q_tail && !G.quit_requested) {
    g_main_context_iteration(NULL, TRUE);
  }
  if (G.q_head != G.q_tail) {
    G.cur_ev = G.queue[G.q_head];
    G.q_head = (G.q_head + 1) % 64;
    return G.cur_ev.kind;
  }
  return GROT_EV_QUIT;
}

int32_t grot_ui_event_arg0(void) { return G.cur_ev.arg0; }
int32_t grot_ui_event_arg1(void) { return G.cur_ev.arg1; }
size_t  grot_ui_event_text_len(void) { return G.cur_ev.text_len; }
uint8_t grot_ui_event_text_byte(size_t idx) {
  if (!G.cur_ev.text || idx >= G.cur_ev.text_len) return 0;
  return (uint8_t)G.cur_ev.text[idx];
}
