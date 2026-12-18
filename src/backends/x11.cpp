#include "engine.hpp"
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace scrollclick {
namespace {
class XMouse {
  Display *display = nullptr;
  int opcode = 0;
  std::vector<int> injectedDevices;
  ClickQueue queue{[this](bool down) {
    if (!XTestFakeButtonEvent(display, 1, down, CurrentTime))
      throw std::runtime_error("XTest click failed");
    XFlush(display);
  }};

  void findInjectedDevices() {
    injectedDevices.clear();
    int count = 0;
    XIDeviceInfo *devices = XIQueryDevice(display, XIAllDevices, &count);
    for (int i = 0; i < count; ++i) {
      if (std::string(devices[i].name).find("XTEST pointer") !=
          std::string::npos)
        injectedDevices.push_back(devices[i].deviceid);
    }
    if (devices)
      XIFreeDeviceInfo(devices);
  }

public:
  ~XMouse() {
    queue.cancel();
    if (display)
      XCloseDisplay(display);
  }
  void start() {
    const char *session = std::getenv("XDG_SESSION_TYPE");
    if (session && std::string(session) == "wayland")
      throw std::runtime_error("X11 backend requires a native X11 session");
    display = XOpenDisplay(nullptr);
    if (!display)
      throw std::runtime_error("Cannot open X11 display");
    int eventBase, errorBase, major = 2, minor = 1;
    if (!XQueryExtension(display, "XInputExtension", &opcode, &eventBase,
                         &errorBase) ||
        XIQueryVersion(display, &major, &minor) != Success ||
        (major == 2 && minor < 1) || major < 2)
      throw std::runtime_error("XInput 2.1 or newer is required");
    if (!XTestQueryExtension(display, &eventBase, &errorBase, &major, &minor))
      throw std::runtime_error("XTest extension is required");
    unsigned char bits[XIMaskLen(XI_LASTEVENT)]{};
    XISetMask(bits, XI_RawButtonPress);
    XISetMask(bits, XI_RawButtonRelease);
    XIEventMask mask{XIAllMasterDevices, sizeof(bits), bits};
    // Raw events are delivered to every selected root window. A single root
    // receives the whole desktop's raw events, even on multi-screen servers.
    if (XISelectEvents(display, DefaultRootWindow(display), &mask, 1) != Success)
      throw std::runtime_error("Cannot select XInput2 wheel events");
    findInjectedDevices();
    Window root, child;
    int rx, ry, wx, wy;
    unsigned buttons;
    for (int i = 0; i < ScreenCount(display); ++i) {
      if (XQueryPointer(display, RootWindow(display, i), &root, &child, &rx,
                        &ry, &wx, &wy, &buttons)) {
        queue.physical(buttons & Button1Mask);
        break;
      }
    }
    XFlush(display);
  }
  void step(const Wake &wake) {
    for (int i = 0; i < 128 && XPending(display); ++i) {
      XEvent event{};
      XNextEvent(display, &event);
      if (event.type != GenericEvent || event.xcookie.extension != opcode ||
          !XGetEventData(display, &event.xcookie))
        continue;
      if (event.xcookie.evtype == XI_RawButtonPress ||
          event.xcookie.evtype == XI_RawButtonRelease) {
        const auto &raw = *static_cast<XIRawEvent *>(event.xcookie.data);
        bool pressed = event.xcookie.evtype == XI_RawButtonPress;
        if (raw.detail == 1 &&
            std::find(injectedDevices.begin(), injectedDevices.end(),
                      raw.sourceid) == injectedDevices.end())
          queue.physical(pressed, true);
        if (pressed && (raw.detail == 4 || raw.detail == 5) &&
            selected(raw.detail == 4 ? 1 : -1, options.direction.load()))
          queue.add(1);
      }
      XFreeEventData(display, &event.xcookie);
    }
    queue.tick();
    if (XPending(display))
      return;
    pollfd fds[]{{wake.fd(), POLLIN, 0},
                 {ConnectionNumber(display), POLLIN, 0}};
    if (waitForInput(fds, 2, queue.deadline()) > 0) {
      if (fds[0].revents & POLLIN)
        wake.drain();
      if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL))
        throw std::runtime_error("X11 display disconnected");
    }
  }
};

} // namespace

void runX11(RunContext &context) {
  auto &wake = context.wake;
  auto &stopping = context.stopping;
  XMouse mouse;
  mouse.start();
  context.running();
  while (!stopping)
    mouse.step(wake);
}
} // namespace scrollclick
