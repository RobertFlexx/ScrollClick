#include "engine.hpp"
#include <filesystem>
#include <libevdev/libevdev-uinput.h>
#include <libevdev/libevdev.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace scrollclick {
namespace {
constexpr const char *InputDirectory = "/dev/input";
constexpr const char *VirtualPrefix = "ScrollClick: ";
#ifdef __linux__
constexpr const char *PermissionHint = "Run sudo scripts/setup-wheel.sh, then sign in again (or use the new group).";
#else
constexpr const char *PermissionHint = "Check evdev and uinput permissions, or use the X11 backend.";
#endif

std::string readText(const std::filesystem::path &path) {
  std::ifstream input(path);
  std::string value;
  std::getline(input, value);
  return value;
}

// sysfs identifies likely wheel devices even when the event node is unreadable.
// Always confirm capabilities with libevdev before grabbing a device.
std::optional<bool> wheelCandidate(const std::filesystem::path &path) {
#ifdef __linux__
  auto device = std::filesystem::path("/sys/class/input") / path.filename() / "device";
  auto name = readText(device / "name");
  if (name.compare(0, std::char_traits<char>::length(VirtualPrefix), VirtualPrefix) == 0)
    return false;
  std::istringstream bits(readText(device / "capabilities/rel"));
  unsigned long long word = 0;
  bool found = false;
  while (bits >> std::hex >> word)
    found = true;
  if (found)
    return (word & ((1ULL << REL_WHEEL) | (1ULL << REL_WHEEL_HI_RES))) != 0;
#else
  (void)path;
#endif
  return std::nullopt;
}

std::string deviceLabel(const std::filesystem::path &path) {
  auto name = readText(std::filesystem::path("/sys/class/input") / path.filename() / "device/name");
  return path.string() + (name.empty() ? "" : " (" + name + ")");
}

std::vector<std::filesystem::path> eventPaths() {
  std::vector<std::filesystem::path> paths;
  std::error_code error;
  std::filesystem::directory_iterator entry(InputDirectory, error), end;
  for (; !error && entry != end; entry.increment(error)) {
    auto name = entry->path().filename().string();
    if (name.size() > 5 && name.compare(0, 5, "event") == 0 &&
        name.find_first_not_of("0123456789", 5) == std::string::npos)
      paths.push_back(entry->path());
  }
  if (error)
    throw std::runtime_error(std::string("Cannot scan ") + InputDirectory + ": " + error.message() +
                             ". Check that input devices are available on the host. " + PermissionHint);
  std::sort(paths.begin(), paths.end());
  return paths;
}

int openUinput() {
  int fd = open("/dev/uinput", O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    int firstError = errno;
    fd = open("/dev/input/uinput", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
      int error = firstError == ENOENT ? errno : firstError;
      throw std::system_error(error, std::generic_category(),
                              std::string("Cannot open uinput. ") + PermissionHint);
    }
  }
  return fd;
}

class Mouse {
  std::vector<input_event> frame;
  Wheel wheel;
  bool grabbed = false;
  bool leftDown = false;
  int uinputFd = -1;
  ClickQueue queue{[this](bool down) {
    emit(EV_KEY, BTN_LEFT, down);
    emit(EV_SYN, SYN_REPORT, 0);
  }};

  void emit(unsigned type, unsigned code, int value) {
    int result;
    do {
      result = libevdev_uinput_write_event(out, type, code, value);
    } while (result == -EINTR);
    check(result, "Virtual mouse write failed");
    if (type == EV_KEY && code == BTN_LEFT)
      leftDown = value != 0;
  }

  void report() {
    const auto direction = options.direction.load();
    const bool keep = options.keepScroll.load();
    // A high-resolution report can contain both wheel codes for the same movement.
    const bool highResolution = std::any_of(frame.begin(), frame.end(), [](const auto &event) {
      return event.type == EV_REL && event.code == REL_WHEEL_HI_RES;
    });
    bool forwarded = false;
    for (const auto &event : frame) {
      if (event.type == EV_REL &&
          (event.code == REL_WHEEL || event.code == REL_WHEEL_HI_RES)) {
        int64_t steps = 0;
        if (event.code == REL_WHEEL_HI_RES)
          steps = wheel.selectedSteps(event.value, direction);
        else if (!highResolution)
          steps = wheel.selectedSteps(event.value, direction, 1);
        if (steps)
          queue.add(std::abs(steps));
        if (!keep && selected(event.value, direction))
          continue;
      }
      if (event.type == EV_KEY && event.code == BTN_LEFT) {
        if (queue.held() == (event.value != 0))
          continue;
        queue.physical(event.value != 0);
        if (leftDown == (event.value != 0))
          continue;
      }
      emit(event.type, event.code, event.value);
      forwarded = true;
    }
    frame.clear();
    if (forwarded)
      emit(EV_SYN, SYN_REPORT, 0);
    queue.tick();
  }

  void resync() {
    frame.clear();
    wheel.remainder = 0;
    queue.cancel();
    input_event event{};
    int result;
    while ((result = libevdev_next_event(dev, LIBEVDEV_READ_FLAG_SYNC,
                                         &event)) != -EAGAIN) {
      if (result == -EINTR)
        continue;
      check(result, "Cannot recover mouse state");
      if (event.type != EV_SYN && event.type != EV_KEY)
        emit(event.type, event.code, event.value);
    }
    // A discarded partial report may contain button changes that libevdev
    // already knows about. Restore every key from the synchronized state.
    for (unsigned code = 0; code <= KEY_MAX; ++code) {
      if (!libevdev_has_event_code(dev, EV_KEY, code))
        continue;
      int value = libevdev_get_event_value(dev, EV_KEY, code);
      if (code == BTN_LEFT)
        queue.physical(value != 0);
      emit(EV_KEY, code, value);
    }
    emit(EV_SYN, SYN_REPORT, 0);
  }

public:
  int fd = -1;
  libevdev *dev = nullptr;
  libevdev_uinput *out = nullptr;
  bool buffered = false;
  std::filesystem::path path;
  Deadline readyAt = NoDeadline;
  bool isGrabbed() const { return grabbed; }

  Mouse() { frame.reserve(32); }
  ~Mouse() {
    queue.cancel();
    if (out) {
      if (leftDown) {
        libevdev_uinput_write_event(out, EV_KEY, BTN_LEFT, 0);
        libevdev_uinput_write_event(out, EV_SYN, SYN_REPORT, 0);
      }
      libevdev_uinput_destroy(out);
    }
    if (uinputFd >= 0)
      close(uinputFd);
    if (grabbed)
      libevdev_grab(dev, LIBEVDEV_UNGRAB);
    if (dev)
      libevdev_free(dev);
    if (fd >= 0)
      close(fd);
  }

  bool openDevice(const std::filesystem::path &devicePath) {
    path = devicePath;
    fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      check(-errno, "Cannot open " + deviceLabel(path));
    check(libevdev_new_from_fd(fd, &dev), "Cannot inspect " + deviceLabel(path));
    const std::string name = libevdev_get_name(dev) ? libevdev_get_name(dev) : "";
    return name.compare(0, std::char_traits<char>::length(VirtualPrefix), VirtualPrefix) != 0 &&
           libevdev_has_event_code(dev, EV_KEY, BTN_LEFT) &&
           (libevdev_has_event_code(dev, EV_REL, REL_WHEEL) ||
            libevdev_has_event_code(dev, EV_REL, REL_WHEEL_HI_RES));
  }

  void createVirtual() {
    std::string name = std::string(VirtualPrefix) + (libevdev_get_name(dev) ? libevdev_get_name(dev) : "Mouse");
    libevdev_set_name(dev, name.c_str());
    libevdev_set_id_bustype(dev, BUS_VIRTUAL);
    uinputFd = openUinput();
    check(libevdev_uinput_create_from_device(dev, uinputFd, &out),
          "Cannot create virtual mouse for " + path.string());
    readyAt = Clock::now() + milliseconds(300);
  }

  void grab() {
    check(libevdev_grab(dev, LIBEVDEV_GRAB), "Cannot grab mouse");
    grabbed = true;
    input_event event{};
    int result;
    do {
      result = libevdev_next_event(dev, LIBEVDEV_READ_FLAG_FORCE_SYNC, &event);
    } while (result == -EINTR);
    if (result != -EAGAIN)
      check(result, "Cannot synchronize mouse");
    resync();
  }

  void tick() { queue.tick(); }
  Deadline deadline() const { return queue.deadline(); }

  void readEvents(const std::atomic<bool> &stopping) {
    buffered = false;
    for (int i = 0; i < 128 && !stopping; ++i) {
      input_event event{};
      int result = libevdev_next_event(dev, LIBEVDEV_READ_FLAG_NORMAL, &event);
      if (result == -EAGAIN)
        return;
      if (result == -EINTR)
        continue;
      check(result, "Cannot read mouse");
      if (result == LIBEVDEV_READ_STATUS_SYNC) {
        resync();
      } else if (event.type == EV_SYN && event.code == SYN_REPORT) {
        report();
      } else if (frame.size() < 4096) {
        frame.push_back(event);
      } else {
        // Bound memory use if a broken driver never sends SYN_REPORT.
        throw std::runtime_error("Mouse report exceeded 4096 events");
      }
    }
    buffered = true;
  }
};

} // namespace

int diagnoseEvdev() {
  bool accessible = false;
  bool uinput = false;
  try {
    auto paths = eventPaths();
    for (const auto &path : paths) {
      if (wheelCandidate(path) == false)
        continue;
      try {
        Mouse mouse;
        if (mouse.openDevice(path)) {
          std::cout << deviceLabel(path) << ": wheel mouse, readable\n";
          accessible = true;
        }
      } catch (const std::exception &e) {
        std::cout << e.what() << '\n';
      }
    }
    if (!accessible)
      std::cout << "No readable wheel mouse. " << PermissionHint << '\n';
  } catch (const std::exception &e) {
    std::cout << e.what() << '\n';
  }
  try {
    close(openUinput());
    uinput = true;
    std::cout << "uinput: writable\n";
  } catch (const std::exception &e) {
    std::cout << e.what() << '\n';
  }
  return accessible && uinput ? 0 : 1;
}

void runEvdev(RunContext &context) {
  auto &wake = context.wake;
  auto &stopping = context.stopping;
  std::vector<std::unique_ptr<Mouse>> mice;
  std::string failure;
  auto nextScan = Clock::now();
  bool running = false;
  size_t lastActiveCount = 0;
  std::string lastFailure;
  std::vector<pollfd> fds;
  std::vector<Mouse *> active;

  while (!stopping) {
    auto now = Clock::now();
    if (now >= nextScan) {
      nextScan = now + seconds(2);
      failure.clear();
      try {
        for (const auto &path : eventPaths()) {
          if (stopping)
            return;
          if (std::any_of(mice.begin(), mice.end(), [&](const auto &mouse) {
                return mouse->path == path;
              }) || wheelCandidate(path) == false)
            continue;
          try {
            auto mouse = std::make_unique<Mouse>();
            if (mouse->openDevice(path)) {
              mouse->createVirtual();
              mice.push_back(std::move(mouse));
            }
          } catch (const std::exception &e) {
            failure = e.what();
          }
        }
      } catch (const std::exception &e) {
        failure = e.what();
      }
    }

    auto deadline = nextScan;
    fds.clear();
    fds.push_back({wake.fd(), POLLIN, 0});
    active.clear();
    for (auto &mouse : mice) {
      if (!mouse->isGrabbed() && now < mouse->readyAt) {
        deadline = std::min(deadline, mouse->readyAt);
        continue;
      }
      try {
        if (!mouse->isGrabbed())
          mouse->grab();
        mouse->tick();
        fds.push_back({mouse->fd, POLLIN, 0});
        active.push_back(mouse.get());
        deadline = std::min(deadline, mouse->buffered ? now : mouse->deadline());
      } catch (const std::exception &e) {
        failure = e.what();
        mouse.reset();
      }
    }
    mice.erase(std::remove(mice.begin(), mice.end(), nullptr), mice.end());
    if (!running && mice.empty()) {
      if (failure.empty())
        failure = "No wheel mouse detected in /dev/input. Connect a wheel mouse and try again.";
      else
        failure += std::string(". ") + PermissionHint;
      throw std::runtime_error(failure);
    }
    if (!active.empty()) {
      if (active.size() != lastActiveCount)
        context.setStatus("Scroll to click enabled on " + std::to_string(active.size()) +
                          (active.size() == 1 ? " mouse" : " mice"));
      if (!running) {
        context.running();
        running = true;
      }
    } else if (running && (lastActiveCount != 0 || failure != lastFailure)) {
      context.setStatus("Waiting for a wheel mouse to reconnect" +
                        (failure.empty() ? std::string{} : " — " + failure));
    }

    lastActiveCount = active.size();
    lastFailure = failure;
    if (waitForInput(fds.data(), fds.size(), deadline) < 0)
      continue;
    if (fds[0].revents & POLLIN)
      wake.drain();
    for (size_t i = 0; i < active.size() && !stopping; ++i) {
      auto mouse = active[i];
      auto events = fds[i + 1].revents;
      try {
        if (events & (POLLERR | POLLHUP | POLLNVAL))
          throw std::runtime_error("Mouse disconnected: " + mouse->path.string());
        if (mouse->buffered || (events & POLLIN))
          mouse->readEvents(stopping);
      } catch (const std::exception &e) {
        failure = e.what();
        mice.erase(std::remove_if(mice.begin(), mice.end(), [mouse](const auto &item) {
          return item.get() == mouse;
        }), mice.end());
        nextScan = Clock::now();
      }
    }
  }
}

} // namespace scrollclick
