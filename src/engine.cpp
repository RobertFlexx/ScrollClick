#include "engine.hpp"

#include <cstdlib>

namespace scrollclick {

const char *backendName(Backend backend) {
  switch (backend) {
  case Backend::Auto: return "Automatic";
  case Backend::Evdev: return "evdev / uinput";
  case Backend::X11: return "X11 / XInput2 (scroll passthrough)";
  case Backend::Windows: return "Windows mouse hook";
  case Backend::MacOS: return "macOS Quartz event tap";
  }
  return "Unknown";
}

bool canSuppressScroll(Backend backend) { return backend != Backend::X11; }

bool nativeX11Session() {
  const char *session = std::getenv("XDG_SESSION_TYPE");
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  const char *display = std::getenv("DISPLAY");
  return display && *display &&
         (!session || std::string(session) != "wayland") &&
         (!wayland || !*wayland);
}

Backend defaultBackend() {
#ifdef SCROLLCLICK_EVDEV
  return Backend::Evdev;
#elif defined(_WIN32)
  return Backend::Windows;
#elif defined(__APPLE__)
  return Backend::MacOS;
#else
  return Backend::X11;
#endif
}

void Engine::notify() {
  if (wake)
    wake->signal();
}

void Engine::stop() {
  stopping = true;
  notify();
  if (worker.joinable())
    worker.join();
  wake.reset();
  state = RunState::Stopped;
}

void Engine::start(Backend backend) {
  stop();
  stats.reset();
  setStatus("");
  wake = std::make_unique<Wake>();
  stopping = false;
  state = RunState::Starting;
  activeBackend = backend == Backend::Auto ? defaultBackend() : backend;
  try {
    worker = std::thread([this, backend] {
      try {
        run(backend);
        state = RunState::Stopped;
      } catch (const std::exception &e) {
        setStatus(e.what());
        state = RunState::Failed;
      }
    });
  } catch (...) {
    stop();
    throw;
  }
}

void Engine::setStatus(std::string text) {
  std::lock_guard<std::mutex> lock(statusMutex);
  statusText = std::move(text);
}

std::string Engine::status() const {
  std::lock_guard<std::mutex> lock(statusMutex);
  return statusText;
}

void Engine::run([[maybe_unused]] Backend backend) {
  RunContext context{*wake, stopping, state,
                     [this](std::string text) { setStatus(std::move(text)); }};
#ifdef SCROLLCLICK_EVDEV
  if (activeBackend == Backend::Evdev) {
    try {
      runEvdev(context);
      return;
    } catch (const std::exception &e) {
#ifdef SCROLLCLICK_X11
      if (backend == Backend::Auto && state == RunState::Starting &&
          !stopping && nativeX11Session()) {
        setStatus(std::string("Using X11 because evdev failed: ") + e.what());
        activeBackend = Backend::X11;
      } else
#endif
        throw;
    }
  }
#endif
#ifdef SCROLLCLICK_X11
  if (activeBackend == Backend::X11) {
    if (!nativeX11Session())
      throw std::runtime_error("X11 requires a native X11 desktop session. Use evdev in Wayland.");
    runX11(context);
    return;
  }
#endif
#ifdef _WIN32
  if (activeBackend == Backend::Windows) {
    runWindows(context);
    return;
  }
#endif
#ifdef __APPLE__
  if (activeBackend == Backend::MacOS) {
    runMacos(context);
    return;
  }
#endif
  throw std::runtime_error("Selected input backend is unavailable in this build");
}

} // namespace scrollclick
