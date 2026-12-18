#include "engine.hpp"
#include <gtk/gtk.h>
#include <iostream>
#include <string>
#include <vector>
#ifdef SCROLLCLICK_X11
#include <X11/Xlib.h>
#endif

using namespace scrollclick;
namespace {
Engine engine;
GtkWidget *enableSwitch, *statusLabel, *countsLabel, *backendLabel, *backendCombo, *keepCheck;
std::vector<Backend> backends;
bool updatingKeep = false;
bool updatingSwitch = false;

void setSwitchOff() {
  updatingSwitch = true;
  gtk_switch_set_active(GTK_SWITCH(enableSwitch), FALSE);
  gtk_switch_set_state(GTK_SWITCH(enableSwitch), FALSE);
  updatingSwitch = false;
}

Backend chosenBackend() {
  const int index = gtk_combo_box_get_active(GTK_COMBO_BOX(backendCombo));
  return index >= 0 ? backends[static_cast<size_t>(index)] : Backend::Auto;
}

void updateBackendControls(Backend backend) {
  const bool canSuppress = canSuppressScroll(backend);
  updatingKeep = true;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(keepCheck),
                               !canSuppress || options.keepScroll.load());
  gtk_widget_set_sensitive(keepCheck, canSuppress);
  updatingKeep = false;
  gtk_label_set_text(GTK_LABEL(backendLabel), backendName(backend));
}

void toggle(GObject *, GParamSpec *, gpointer) {
  if (updatingSwitch)
    return;
  try {
    if (gtk_switch_get_active(GTK_SWITCH(enableSwitch))) {
      gtk_widget_set_sensitive(backendCombo, FALSE);
      engine.start(chosenBackend());
      gtk_label_set_text(GTK_LABEL(statusLabel), "Starting…");
    } else {
      engine.stop();
      gtk_widget_set_sensitive(backendCombo, TRUE);
      updateBackendControls(chosenBackend() == Backend::Auto ? defaultBackend() : chosenBackend());
      gtk_label_set_text(GTK_LABEL(statusLabel), "Normal mouse operation");
    }
  } catch (const std::exception &e) {
    setSwitchOff();
    gtk_widget_set_sensitive(backendCombo, TRUE);
    gtk_label_set_text(GTK_LABEL(statusLabel), e.what());
  }
}

gboolean refresh(gpointer) {
  if (gtk_switch_get_active(GTK_SWITCH(enableSwitch))) {
    switch (engine.state.load()) {
    case RunState::Running: {
      updateBackendControls(engine.activeBackend.load());
      const auto status = engine.status();
      gtk_label_set_text(GTK_LABEL(statusLabel), status.empty() ? "Scroll to click enabled" : status.c_str());
      break;
    }
    case RunState::Failed:
    case RunState::Stopped: {
      engine.stop();
      setSwitchOff();
      gtk_widget_set_sensitive(backendCombo, TRUE);
      updateBackendControls(chosenBackend() == Backend::Auto ? defaultBackend() : chosenBackend());
      const auto status = engine.status();
      gtk_label_set_text(GTK_LABEL(statusLabel), status.empty() ? "Input stopped" : status.c_str());
      break;
    }
    case RunState::Starting:
      break;
    }
  }
  auto text = "Notches: " + std::to_string(stats.notches.load()) +
              "    Clicks: " + std::to_string(stats.clicks.load()) +
              "    Dropped: " + std::to_string(stats.dropped.load());
  gtk_label_set_text(GTK_LABEL(countsLabel), text.c_str());
  return G_SOURCE_CONTINUE;
}

void addSetting(GtkGrid *grid, int row, const char *label,
                std::atomic<int> &value, int min, int max, const char *tip) {
  auto text = gtk_label_new(label);
  gtk_widget_set_halign(text, GTK_ALIGN_START);
  auto spin = gtk_spin_button_new_with_range(min, max, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), value.load());
  gtk_widget_set_tooltip_text(spin, tip);
  gtk_grid_attach(grid, text, 0, row, 1, 1);
  gtk_grid_attach(grid, spin, 1, row, 1, 1);
  g_signal_connect(spin, "value-changed",
                   G_CALLBACK(+[](GtkSpinButton *button, gpointer data) {
                     static_cast<std::atomic<int> *>(data)->store(
                         gtk_spin_button_get_value_as_int(button));
                     engine.notify();
                   }),
                   &value);
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 2) {
    const std::string argument = argv[1];
    if (argument == "--version") {
      std::cout << "ScrollClick " << SCROLLCLICK_VERSION << '\n';
      return 0;
    }
    if (argument == "--help") {
      std::cout << "ScrollClick [--version | --diagnose | --help]\n";
      return 0;
    }
    if (argument == "--diagnose") {
      std::cout << "ScrollClick " << SCROLLCLICK_VERSION << '\n';
#ifdef SCROLLCLICK_X11
      std::cout << "Native X11 session: " << (nativeX11Session() ? "yes" : "no") << '\n';
#endif
#ifdef SCROLLCLICK_EVDEV
      return diagnoseEvdev();
#else
      std::cout << "Backend: " << backendName(defaultBackend()) << '\n';
      return 0;
#endif
    }
  }
#ifdef SCROLLCLICK_X11
  XInitThreads();
#endif
  if (!gtk_init_check(&argc, &argv)) {
    std::cerr << "Cannot initialize GTK display\n";
    return 1;
  }
  auto window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(window), "ScrollClick");
  gtk_window_set_default_size(GTK_WINDOW(window), 360, -1);
  gtk_container_set_border_width(GTK_CONTAINER(window), 18);
  auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_add(GTK_CONTAINER(window), box);
  auto row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), gtk_label_new("Scroll to click"), FALSE,
                     FALSE, 0);
  enableSwitch = gtk_switch_new();
  gtk_box_pack_end(GTK_BOX(row), enableSwitch, FALSE, FALSE, 0);

  auto grid = GTK_GRID(gtk_grid_new());
  gtk_grid_set_row_spacing(grid, 8);
  gtk_grid_set_column_spacing(grid, 16);
  gtk_grid_set_column_homogeneous(grid, TRUE);
  gtk_box_pack_start(GTK_BOX(box), GTK_WIDGET(grid), FALSE, FALSE, 0);
  addSetting(grid, 0, "Press (ms)", options.holdMs, 1, 100,
             "Duration of each simulated button press");
  addSetting(grid, 1, "Release (ms)", options.gapMs, 1, 100,
             "Time between simulated clicks");
  addSetting(grid, 2, "Clicks per notch", options.multiplier, 1, 10,
             "Number of clicks created by each wheel notch");
  addSetting(grid, 3, "Queue limit", options.queueLimit, 1, 1024,
             "Maximum waiting clicks per mouse; excess clicks are dropped");
  auto directionLabel = gtk_label_new("Wheel direction");
  gtk_widget_set_halign(directionLabel, GTK_ALIGN_START);
  auto direction = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
  for (auto name : {"Both", "Up", "Down"})
    gtk_combo_box_text_append_text(direction, name);
  gtk_combo_box_set_active(GTK_COMBO_BOX(direction), 0);
  gtk_grid_attach(grid, directionLabel, 0, 4, 1, 1);
  gtk_grid_attach(grid, GTK_WIDGET(direction), 1, 4, 1, 1);
#ifdef __APPLE__
  addSetting(grid, 5, "Smooth wheel (px)", options.smoothStep, 0, 300,
             "Pixels per click for smooth scrolling; 0 leaves it unchanged");
#endif
  g_signal_connect(direction, "changed",
                   G_CALLBACK(+[](GtkComboBox *combo, gpointer) {
                     int index = gtk_combo_box_get_active(combo);
                     if (index >= 0)
                       options.direction = static_cast<Direction>(index);
                   }),
                   nullptr);

  backends.push_back(Backend::Auto);
#ifdef SCROLLCLICK_EVDEV
  backends.push_back(Backend::Evdev);
#endif
#ifdef SCROLLCLICK_X11
  backends.push_back(Backend::X11);
#endif
  backendCombo = gtk_combo_box_text_new();
  for (auto backend : backends)
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(backendCombo), backendName(backend));
  gtk_combo_box_set_active(GTK_COMBO_BOX(backendCombo), 0);
  if (backends.size() > 1) {
    auto label = gtk_label_new("Input backend");
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_grid_attach(grid, label, 0, 6, 1, 1);
    gtk_grid_attach(grid, backendCombo, 1, 6, 1, 1);
  } else {
    gtk_box_pack_start(GTK_BOX(box), backendCombo, FALSE, FALSE, 0);
    gtk_widget_set_no_show_all(backendCombo, TRUE);
  }
  keepCheck = gtk_check_button_new_with_label("Keep normal scrolling");
  gtk_box_pack_start(GTK_BOX(box), keepCheck, FALSE, FALSE, 0);
  g_signal_connect(keepCheck, "toggled",
                   G_CALLBACK(+[](GtkToggleButton *button, gpointer) {
                     if (!updatingKeep)
                       options.keepScroll = gtk_toggle_button_get_active(button);
                   }),
                   nullptr);
  backendLabel = gtk_label_new(backendName(defaultBackend()));
  gtk_style_context_add_class(gtk_widget_get_style_context(backendLabel), "dim-label");
  g_signal_connect(backendCombo, "changed", G_CALLBACK(+[](GtkComboBox *, gpointer) {
    auto backend = chosenBackend();
    updateBackendControls(backend == Backend::Auto ? defaultBackend() : backend);
  }), nullptr);
  updateBackendControls(defaultBackend());
  statusLabel = gtk_label_new("Normal mouse operation");
  gtk_label_set_line_wrap(GTK_LABEL(statusLabel), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(statusLabel), 48);
  gtk_label_set_selectable(GTK_LABEL(statusLabel), TRUE);
  countsLabel = gtk_label_new("Notches: 0    Clicks: 0    Dropped: 0");
  gtk_box_pack_start(GTK_BOX(box), backendLabel, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), statusLabel, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), countsLabel, FALSE, FALSE, 0);
  g_signal_connect(enableSwitch, "notify::active", G_CALLBACK(toggle), nullptr);
  g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
  auto timer = g_timeout_add(100, refresh, nullptr);
  gtk_widget_show_all(window);
  gtk_main();
  g_source_remove(timer);
  engine.stop();
  return 0;
}
