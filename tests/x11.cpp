#include "engine.hpp"
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <iostream>

using namespace scrollclick;

bool until(const std::function<bool()> &condition) {
  const auto deadline = Clock::now() + seconds(3);
  while (!condition() && Clock::now() < deadline)
    std::this_thread::sleep_for(milliseconds(5));
  return condition();
}

int main() {
  XInitThreads();
  Display *display = XOpenDisplay(nullptr);
  if (!display) {
    std::cerr << "Cannot open test display\n";
    return 1;
  }
  Engine engine;
  int result = 0;
  try {
    options.direction = Direction::Up;
    engine.start(Backend::X11);
    if (!until([&] { return engine.state != RunState::Starting; }) ||
        engine.state != RunState::Running)
      throw std::runtime_error("X11 backend did not start: " + engine.status());
    XTestFakeButtonEvent(display, 5, True, CurrentTime);
    XTestFakeButtonEvent(display, 5, False, CurrentTime);
    XTestFakeButtonEvent(display, 4, True, CurrentTime);
    XTestFakeButtonEvent(display, 4, False, CurrentTime);
    XSync(display, False);
    if (!until([] { return stats.clicks.load() >= 1; }))
      throw std::runtime_error("X11 up-wheel event did not generate a click");
    if (stats.notches != 1 || stats.clicks != 1)
      throw std::runtime_error("X11 direction filtering or click count is incorrect");
    engine.stop();
    if (engine.state != RunState::Stopped)
      throw std::runtime_error("X11 backend did not stop");
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    result = 1;
  }
  engine.stop();
  XCloseDisplay(display);
  return result;
}
