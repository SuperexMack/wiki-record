#include "border.h"
#include <algorithm>
#include <string>

namespace wr {
namespace {

struct Theme {
  const char* name;
  unsigned from, to, glow1, glow2;
};

const Theme kThemes[] = {
    {"Aurora", 0x0f2027, 0x2c5364, 0x00f5a0, 0x7b61ff},
    {"Sunset", 0xff5f6d, 0xffc371, 0xff2e93, 0xffe29a},
    {"Ocean", 0x0052d4, 0x6fb1fc, 0x00e5ff, 0x3a1cff},
    {"Grape", 0x41295a, 0x8e54e9, 0xff6ec4, 0x4776e6},
    {"Peach", 0xffecd2, 0xfcb69f, 0xff8fab, 0xfff1a8},
    {"Mint", 0x11998e, 0x38ef7d, 0xd4fc79, 0x00b4db},
    {"Candy", 0xfc5c7d, 0x6a82fb, 0xffb6ff, 0x66e0ff},
    {"Midnight", 0x0b0c1e, 0x232558, 0x5e6ad2, 0x9d4edd},
    {"Fire", 0x870000, 0xf7971e, 0xff005c, 0xffd200},
    {"Sky", 0x89f7fe, 0x66a6ff, 0xffffff, 0xc2a7ff},
    {"Graphite", 0x141517, 0x3b3e45, 0x6b7280, 0x1f2937},
    {"Gold", 0x3a2a0a, 0xc99a2e, 0xfff1b8, 0xb8860b},
};
constexpr int kCount = sizeof(kThemes) / sizeof(kThemes[0]);

struct Settings {
  bool enabled = false;
  int style = 0, padding = 8, corners = 18;
};

std::string ini_path() {
  gchar* p = g_build_filename(g_get_user_config_dir(), "wiki-record", "border.ini", nullptr);
  std::string s = p;
  g_free(p);
  return s;
}

Settings read_settings() {
  Settings s;
  GKeyFile* kf = g_key_file_new();
  if (g_key_file_load_from_file(kf, ini_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
    auto number = [&](const char* key, int fallback, int lo, int hi) {
      if (!g_key_file_has_key(kf, "border", key, nullptr)) return fallback;
      return std::clamp(g_key_file_get_integer(kf, "border", key, nullptr), lo, hi);
    };
    s.enabled = g_key_file_get_boolean(kf, "border", "enabled", nullptr);
    s.style = number("style", 0, 0, kCount - 1);
    s.padding = number("padding", 8, 3, 18);
    s.corners = number("corners", 18, 0, 48);
  }
  g_key_file_free(kf);
  return s;
}

void set_rgba(cairo_t* cr, unsigned hex, double a = 1.0) {
  cairo_set_source_rgba(cr, ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0,
                        (hex & 255) / 255.0, a);
}

void add_stop(cairo_pattern_t* p, double at, unsigned hex, double a) {
  cairo_pattern_add_color_stop_rgba(p, at, ((hex >> 16) & 255) / 255.0,
                                    ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, a);
}

void rounded(cairo_t* cr, double x, double y, double w, double h, double r) {
  r = std::max(0.0, std::min(r, std::min(w, h) / 2));
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

// Smooth gradient with two soft colour glows.
void paint_wallpaper(cairo_t* cr, int W, int H, const Theme& t) {
  cairo_pattern_t* p = cairo_pattern_create_linear(0, 0, W, H);
  add_stop(p, 0, t.from, 1);
  add_stop(p, 1, t.to, 1);
  cairo_set_source(cr, p);
  cairo_rectangle(cr, 0, 0, W, H);
  cairo_fill(cr);
  cairo_pattern_destroy(p);
  auto glow = [&](double x, double y, unsigned c) {
    cairo_pattern_t* g = cairo_pattern_create_radial(x, y, 0, x, y, std::max(W, H) * 0.6);
    add_stop(g, 0, c, 0.75);
    add_stop(g, 1, c, 0);
    cairo_set_source(cr, g);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
  };
  glow(W * 0.9, H * 0.05, t.glow1);
  glow(W * 0.08, H * 0.95, t.glow2);
}

struct Layout {
  double x, y, w, h, r, scale;
};

Layout layout_for(int W, int H, const Settings& s) {
  const double k = 1.0 - 2.0 * s.padding / 100.0;
  const double w = W * k, h = H * k;
  return {(W - w) / 2, (H - h) / 2, w, h, s.corners * std::min(W, H) / 1080.0, k};
}

// Wallpaper plus the drop shadow. Built once and reused for every frame.
cairo_surface_t* make_backdrop(int W, int H, const Settings& s) {
  cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  cairo_t* cr = cairo_create(out);
  paint_wallpaper(cr, W, H, kThemes[s.style]);
  const Layout l = layout_for(W, H, s);
  const double spread = std::min(W, H) * 0.045;
  for (int i = 16; i >= 1; --i) {
    const double d = spread * i / 16;
    rounded(cr, l.x - d, l.y - d + spread * 0.35, l.w + 2 * d, l.h + 2 * d, l.r + d);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.035);
    cairo_fill(cr);
  }
  cairo_destroy(cr);
  return out;
}

// Draws the screen image scaled down, with rounded corners, on top of the backdrop.
void compose(cairo_t* cr, cairo_surface_t* backdrop, cairo_surface_t* screen, int W, int H,
             const Settings& s) {
  const Layout l = layout_for(W, H, s);
  cairo_save(cr);
  cairo_set_source_surface(cr, backdrop, 0, 0);
  cairo_paint(cr);
  rounded(cr, l.x, l.y, l.w, l.h, l.r);
  cairo_clip_preserve(cr);
  cairo_save(cr);
  cairo_translate(cr, l.x, l.y);
  cairo_scale(cr, l.scale, l.scale);
  cairo_set_source_surface(cr, screen, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint(cr);
  cairo_restore(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, 0.18);  // thin glass edge
  cairo_set_line_width(cr, 2);
  cairo_stroke(cr);
  cairo_restore(cr);
}

struct Overlay {
  Settings s;
  int w = 0, h = 0;
  cairo_surface_t* backdrop = nullptr;
  cairo_surface_t* copy = nullptr;
  void clear() {
    if (backdrop) cairo_surface_destroy(backdrop);
    if (copy) cairo_surface_destroy(copy);
    backdrop = copy = nullptr;
  }
  ~Overlay() { clear(); }
};

void on_frame(GstElement*, cairo_t* cr, guint64, guint64, gpointer d) {
  auto* o = static_cast<Overlay*>(d);
  cairo_surface_t* frame = cairo_get_target(cr);
  if (cairo_surface_get_type(frame) != CAIRO_SURFACE_TYPE_IMAGE) return;
  const int W = cairo_image_surface_get_width(frame), H = cairo_image_surface_get_height(frame);
  if (W != o->w || H != o->h) {
    o->clear();
    o->w = W;
    o->h = H;
    o->backdrop = make_backdrop(W, H, o->s);
    o->copy = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  }
  // Keep a copy of the screen, because the frame itself is about to be painted over.
  cairo_surface_flush(frame);
  cairo_t* c = cairo_create(o->copy);
  cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_surface(c, frame, 0, 0);
  cairo_paint(c);
  cairo_destroy(c);
  compose(cr, o->backdrop, o->copy, W, H, o->s);
}

// A pretend desktop window, used only by the preview.
cairo_surface_t* make_sample_screen(int W, int H) {
  cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  cairo_t* cr = cairo_create(out);
  cairo_scale(cr, W / 160.0, H / 90.0);
  auto box = [&](double x, double y, double w, double h, unsigned c) {
    set_rgba(cr, c);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
  };
  box(0, 0, 160, 90, 0x17181c);
  box(0, 0, 160, 9, 0x24262c);
  box(4, 3, 3, 3, 0xff5f57);
  box(9, 3, 3, 3, 0xfebc2e);
  box(14, 3, 3, 3, 0x28c840);
  box(0, 9, 36, 81, 0x1e2025);
  for (int i = 0; i < 6; ++i) box(6, 17 + i * 8, 22, 2.5, 0x4a4d57);
  box(46, 18, 60, 5, 0xe6e6e8);
  for (int i = 0; i < 4; ++i) box(46, 30 + i * 6, 100 - i * 9, 2.5, 0x6b6e78);
  box(46, 60, 46, 20, 0x5e6ad2);
  box(98, 60, 46, 20, 0x2f9e78);
  cairo_destroy(cr);
  return out;
}

}  // namespace

void attach_border(GstElement* pipeline, int style) {
  GstElement* el = gst_bin_get_by_name(GST_BIN(pipeline), "border");
  if (!el) return;
  auto* o = new Overlay;
  o->s = read_settings();
  o->s.style = std::clamp(style, 0, kCount - 1);
  g_object_set_data_full(G_OBJECT(el), "wr-border", o,
                         [](gpointer p) { delete static_cast<Overlay*>(p); });
  g_signal_connect(el, "draw", G_CALLBACK(on_frame), o);
  gst_object_unref(el);
}

void BorderDesigner::load() {
  const Settings s = read_settings();
  enabled_ = s.enabled;
  style_ = s.style;
  padding_ = s.padding;
  corners_ = s.corners;
}

void BorderDesigner::save() const {
  GKeyFile* kf = g_key_file_new();
  g_key_file_set_boolean(kf, "border", "enabled", enabled_);
  g_key_file_set_integer(kf, "border", "style", style_);
  g_key_file_set_integer(kf, "border", "padding", padding_);
  g_key_file_set_integer(kf, "border", "corners", corners_);
  gchar* dir = g_path_get_dirname(ini_path().c_str());
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  g_key_file_save_to_file(kf, ini_path().c_str(), nullptr);
  g_key_file_free(kf);
}

GtkWidget* BorderDesigner::build_page() {
  load();
  GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_set_border_width(GTK_CONTAINER(page), 20);

  GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  switch_ = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(switch_), enabled_);
  gtk_box_pack_start(GTK_BOX(row), gtk_label_new("Designed recording"), FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(row), switch_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), row, FALSE, FALSE, 0);

  preview_ = gtk_drawing_area_new();
  gtk_widget_set_size_request(preview_, 560, 315);
  gtk_widget_set_halign(preview_, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(page), preview_, FALSE, FALSE, 0);

  GtkWidget* grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
  gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
  GtkWidget* first = nullptr;
  for (int i = 0; i < kCount; ++i) {
    GtkWidget* b = gtk_radio_button_new_from_widget(first ? GTK_RADIO_BUTTON(first) : nullptr);
    if (!first) first = b;
    gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(b), FALSE);  // look like a button
    gtk_widget_set_tooltip_text(b, kThemes[i].name);
    GtkWidget* swatch = gtk_drawing_area_new();
    gtk_widget_set_size_request(swatch, 56, 32);
    g_object_set_data(G_OBJECT(swatch), "theme", GINT_TO_POINTER(i));
    g_signal_connect(swatch, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
      const int id = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "theme"));
      const int W = gtk_widget_get_allocated_width(w);
      const int H = gtk_widget_get_allocated_height(w);
      rounded(cr, 0, 0, W, H, 7);
      cairo_clip(cr);
      paint_wallpaper(cr, W, H, kThemes[id]);
      return TRUE;
    }), nullptr);
    gtk_container_add(GTK_CONTAINER(b), swatch);
    g_object_set_data(G_OBJECT(b), "theme", GINT_TO_POINTER(i));
    gtk_grid_attach(GTK_GRID(grid), b, i % 6, i / 6, 1, 1);
  }
  // Select the saved theme first, then connect, so that opening the app changes nothing.
  GList* buttons = gtk_container_get_children(GTK_CONTAINER(grid));
  for (GList* it = buttons; it; it = it->next) {
    const int id = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(it->data), "theme"));
    if (id == style_) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(it->data), TRUE);
  }
  for (GList* it = buttons; it; it = it->next) {
    g_signal_connect(it->data, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
      if (!gtk_toggle_button_get_active(b)) return;
      auto* self = static_cast<BorderDesigner*>(d);
      self->style_ = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "theme"));
      self->save();
      gtk_switch_set_active(GTK_SWITCH(self->switch_), TRUE);
      gtk_widget_queue_draw(self->preview_);
    }), this);
  }
  g_list_free(buttons);
  gtk_box_pack_start(GTK_BOX(page), grid, FALSE, FALSE, 0);

  auto slider = [&](const char* label, int lo, int hi, int value, const char* key) {
    GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget* name = gtk_label_new(label);
    gtk_widget_set_size_request(name, 90, -1);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    GtkWidget* s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 1);
    gtk_range_set_value(GTK_RANGE(s), value);
    g_object_set_data(G_OBJECT(s), "key", const_cast<char*>(key));
    g_signal_connect(s, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
      auto* self = static_cast<BorderDesigner*>(d);
      const std::string k = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "key"));
      const int v = int(gtk_range_get_value(r));
      if (k == "padding") self->padding_ = v;
      else self->corners_ = v;
      self->save();
      gtk_widget_queue_draw(self->preview_);
    }), this);
    gtk_box_pack_start(GTK_BOX(line), name, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(line), s, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(page), line, FALSE, FALSE, 0);
  };
  slider("Padding", 3, 18, padding_, "padding");
  slider("Corners", 0, 48, corners_, "corners");

  GtkWidget* note = gtk_label_new("Applies to new recordings. Smart zoom is skipped while this is on.");
  gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
  gtk_box_pack_start(GTK_BOX(page), note, FALSE, FALSE, 0);

  g_signal_connect(switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<BorderDesigner*>(d);
    self->enabled_ = gtk_switch_get_active(GTK_SWITCH(o));
    self->save();
  }), this);
  g_signal_connect(preview_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
    auto* self = static_cast<BorderDesigner*>(d);
    const int W = gtk_widget_get_allocated_width(w);
      const int H = gtk_widget_get_allocated_height(w);
    Settings s;
    s.style = self->style_;
    s.padding = self->padding_;
    s.corners = self->corners_;
    cairo_surface_t* back = make_backdrop(W, H, s);
    cairo_surface_t* screen = make_sample_screen(W, H);
    rounded(cr, 0, 0, W, H, 10);
    cairo_clip(cr);
    compose(cr, back, screen, W, H, s);
    cairo_surface_destroy(back);
    cairo_surface_destroy(screen);
    return TRUE;
  }), this);

  GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(scroll), page);
  return scroll;
}

}  // namespace wr