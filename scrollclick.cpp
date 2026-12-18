// C++17, GTK 3. Build from the appropriate platform's terminal.
// clang-format off
// Linux / FreeBSD (requires evdev and uinput access):
// c++ -O2 -std=c++17 scrollclick.cpp -o scrollclick $(pkg-config --cflags --libs gtk+-3.0 libevdev) -pthread
// Windows (MSYS2 UCRT64):
// g++ -O2 -std=c++17 scrollclick.cpp -o scrollclick.exe $(pkg-config --cflags --libs gtk+-3.0) -luser32 -pthread
// macOS (requires Accessibility and Input Monitoring permissions):
// c++ -O2 -std=c++17 scrollclick.cpp -o scrollclick $(pkg-config --cflags --libs gtk+-3.0) -framework ApplicationServices -framework CoreFoundation -pthread
// OpenBSD / NetBSD / other X11 Unix (also optional on Linux/FreeBSD):
// c++ -O2 -std=c++17 -DSCROLLCLICK_X11 scrollclick.cpp -o scrollclick $(pkg-config --cflags --libs gtk+-3.0 x11 xi xtst) -pthread
// clang-format on

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#elif !defined(SCROLLCLICK_X11) && (defined(__linux__) || defined(__FreeBSD__))
#define SCROLLCLICK_EVDEV
#include <filesystem>
#include <libevdev/libevdev-uinput.h>
#include <libevdev/libevdev.h>
#if defined(__FreeBSD__) && __has_include(<dev/evdev/input.h>)
#include <dev/evdev/input.h>
#else
#include <linux/input.h>
#endif
#else
#ifndef SCROLLCLICK_X11
#define SCROLLCLICK_X11
#endif
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#endif

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <gtk/gtk.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace std::chrono;
using Clock = steady_clock;
using Deadline = Clock::time_point;
constexpr auto NoDeadline = Deadline::max();

enum class Direction { Both, Up, Down };
struct Options {
  std::atomic<int> holdMs{5}, gapMs{5}, multiplier{1}, queueLimit{32};
#ifdef __APPLE__
  std::atomic<int> smoothStep{0};
#endif
  std::atomic<Direction> direction{Direction::Both};
  std::atomic<bool> keepScroll{false};
} options;

struct Statistics {
  std::atomic<uint64_t> notches{0}, clicks{0}, dropped{0};
  void reset() { notches = clicks = dropped = 0; }
} stats;

bool selected(int64_t delta, Direction direction) {
  return delta != 0 && (direction == Direction::Both ||
                        (delta > 0 ? direction == Direction::Up
                                   : direction == Direction::Down));
}

// Keep partial high-resolution wheel movement between reports.
struct Wheel {
  int64_t remainder = 0;
  int units = 120;

  int64_t steps(int64_t delta, int step = 120) {
    if (step != units) {
      remainder = 0;
      units = step;
    }
    remainder += delta;
    const auto result = remainder / units;
    remainder %= units;
    return result;
  }
};

class ClickQueue {
  std::function<void(bool)> output;
  Deadline due = Clock::now();
  uint64_t pending = 0;
  bool physicalDown = false;
  bool syntheticDown = false;

  void trim() {
    const auto limit = static_cast<uint64_t>(options.queueLimit.load());
    if (pending > limit) {
      stats.dropped += pending - limit;
      pending = limit;
    }
  }

public:
  explicit ClickQueue(std::function<void(bool)> output)
      : output(std::move(output)) {}
  ClickQueue(const ClickQueue &) = delete;
  ClickQueue &operator=(const ClickQueue &) = delete;

  void add(uint64_t notches) {
    stats.notches += notches;
    pending += notches * options.multiplier.load();
    trim();
  }

  void physical(bool down, bool releaseSynthetic = false) {
    if (down == physicalDown)
      return;
    physicalDown = down;
    // A real press takes ownership of an already-held synthetic button.
    if (down && syntheticDown) {
      if (releaseSynthetic)
        output(false);
      syntheticDown = false;
      ++stats.dropped;
    }
    if (!down)
      due = Clock::now() + milliseconds(options.gapMs.load());
  }

  bool held() const { return physicalDown; }

  void tick() {
    trim();
    if (Clock::now() < due)
      return;
    if (syntheticDown) {
      output(false);
      syntheticDown = false;
      ++stats.clicks;
      due = Clock::now() + milliseconds(options.gapMs.load());
    } else if (pending && !physicalDown) {
      --pending;
      syntheticDown = true;
      output(true);
      due = Clock::now() + milliseconds(options.holdMs.load());
    }
  }

  Deadline deadline() const {
    return syntheticDown || (pending && !physicalDown) ? due : NoDeadline;
  }

  void cancel() noexcept {
    stats.dropped += pending;
    pending = 0;
    if (syntheticDown) {
      try {
        output(false);
        ++stats.clicks;
      } catch (...) {
        ++stats.dropped;
      }
      syntheticDown = false;
    }
  }
};

#ifdef _WIN32
class Wake {
  HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);

public:
  Wake() {
    if (!handle)
      throw std::runtime_error("Cannot create wake event");
  }
  ~Wake() { CloseHandle(handle); }
  HANDLE fd() const { return handle; }
  void signal() const { SetEvent(handle); }
};
#else
void check(int result, const std::string &message) {
  if (result < 0)
    throw std::system_error(-result, std::generic_category(), message);
}

class Wake {
  int fds[2];

public:
  Wake() {
    if (pipe(fds) < 0)
      check(-errno, "Cannot create wake pipe");
    for (int fd : fds) {
      if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
          fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        int error = errno;
        close(fds[0]);
        close(fds[1]);
        check(-error, "Cannot configure wake pipe");
      }
    }
  }
  ~Wake() {
    close(fds[0]);
    close(fds[1]);
  }
  int fd() const { return fds[0]; }
  void signal() const {
    const char byte = 0;
    while (write(fds[1], &byte, 1) < 0 && errno == EINTR) {
    }
  }
  void drain() const {
    char buffer[128];
    while (read(fds[0], buffer, sizeof(buffer)) > 0) {
    }
  }
};

#ifndef __APPLE__
int waitForInput(pollfd *fds, size_t count, Deadline deadline) {
#ifdef __linux__
  timespec timeout{};
  if (deadline != NoDeadline) {
    auto remaining =
        std::max(nanoseconds::zero(),
                 duration_cast<nanoseconds>(deadline - Clock::now()));
    timeout.tv_sec = duration_cast<seconds>(remaining).count();
    timeout.tv_nsec = (remaining % seconds(1)).count();
  }
  int result =
      ppoll(fds, count, deadline == NoDeadline ? nullptr : &timeout, nullptr);
#else
  int timeout =
      deadline == NoDeadline
          ? -1
          : static_cast<int>(std::max<int64_t>(
                0, ceil<milliseconds>(deadline - Clock::now()).count()));
  int result = poll(fds, count, timeout);
#endif
  if (result < 0 && errno != EINTR)
    check(-errno, "Input wait failed");
  return result;
}
#endif
#endif

enum class RunState { Stopped, Starting, Running, Failed };

class Engine {
  std::unique_ptr<Wake> wake;
  std::thread worker;
  std::atomic<bool> stopping{false};
  std::string error;
  void run();

public:
  std::atomic<RunState> state{RunState::Stopped};
  ~Engine() { stop(); }

  void notify() {
    if (wake)
      wake->signal();
  }
  void stop() {
    stopping = true;
    notify();
    if (worker.joinable())
      worker.join();
    wake.reset();
    state = RunState::Stopped;
  }
  void start() {
    stop();
    stats.reset();
    error.clear();
    wake = std::make_unique<Wake>();
    stopping = false;
    state = RunState::Starting;
    try {
      worker = std::thread([this] {
        try {
          run();
          state = RunState::Stopped;
        } catch (const std::exception &e) {
          error = e.what();
          state = RunState::Failed;
        }
      });
    } catch (...) {
      stop();
      throw;
    }
  }
  const std::string &lastError() const { return error; }
};

#ifdef SCROLLCLICK_EVDEV
constexpr const char *BackendName = "evdev / uinput";
constexpr bool CanSuppressScroll = true;

class Mouse {
  std::vector<input_event> frame;
  Wheel wheel;
  bool grabbed = false;
  bool legacyWheel = false;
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
    bool forwarded = false;
    for (const auto &event : frame) {
      if (event.type == EV_REL &&
          (event.code == REL_WHEEL || event.code == REL_WHEEL_HI_RES)) {
        int64_t steps = 0;
        if (event.code == REL_WHEEL && legacyWheel)
          steps = event.value;
        else if (event.code == REL_WHEEL_HI_RES && !legacyWheel)
          steps = wheel.steps(event.value);
        if (selected(steps, direction))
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

  bool openDevice(const char *path) {
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 || libevdev_new_from_fd(fd, &dev) < 0)
      return false;
    legacyWheel = libevdev_has_event_code(dev, EV_REL, REL_WHEEL);
    return libevdev_get_id_bustype(dev) != BUS_VIRTUAL &&
           libevdev_has_event_code(dev, EV_KEY, BTN_LEFT) &&
           libevdev_has_event_code(dev, EV_REL, REL_X) &&
           libevdev_has_event_code(dev, EV_REL, REL_Y) &&
           (legacyWheel ||
            libevdev_has_event_code(dev, EV_REL, REL_WHEEL_HI_RES));
  }

  void createVirtual() {
    std::string name = std::string("ScrollClick: ") + libevdev_get_name(dev);
    libevdev_set_name(dev, name.c_str());
    libevdev_set_id_bustype(dev, BUS_VIRTUAL);
    uinputFd = open("/dev/uinput", O_RDWR | O_CLOEXEC);
    if (uinputFd < 0 && errno == ENOENT)
      uinputFd = open("/dev/input/uinput", O_RDWR | O_CLOEXEC);
    if (uinputFd < 0)
      check(-errno, "Cannot open uinput");
    check(libevdev_uinput_create_from_device(dev, uinputFd, &out),
          "Cannot create virtual mouse");
  }

  void grab() {
    check(libevdev_grab(dev, LIBEVDEV_GRAB), "Cannot grab mouse");
    grabbed = true;
    input_event event{};
    check(libevdev_next_event(dev, LIBEVDEV_READ_FLAG_FORCE_SYNC, &event),
          "Cannot synchronize mouse");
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
      } else {
        frame.push_back(event);
      }
    }
    buffered = true;
  }
};

void Engine::run() {
  std::vector<std::unique_ptr<Mouse>> mice;
  for (const auto &entry : std::filesystem::directory_iterator("/dev/input")) {
    if (stopping)
      return;
    if (entry.path().filename().string().compare(0, 5, "event") != 0)
      continue;
    auto mouse = std::make_unique<Mouse>();
    if (mouse->openDevice(entry.path().c_str()))
      mice.push_back(std::move(mouse));
  }
  if (mice.empty())
    throw std::runtime_error("No accessible wheel mouse in /dev/input");
  for (auto &mouse : mice) {
    if (stopping)
      return;
    mouse->createVirtual();
  }
  // Allow the desktop to discover the virtual devices before grabbing.
  pollfd wakeFd{wake->fd(), POLLIN, 0};
  auto ready = Clock::now() + milliseconds(250);
  while (!stopping && Clock::now() < ready) {
    if (waitForInput(&wakeFd, 1, ready) > 0)
      wake->drain();
  }
  std::vector<pollfd> fds{{wake->fd(), POLLIN, 0}};
  for (auto &mouse : mice) {
    if (stopping)
      return;
    mouse->grab();
    fds.push_back({mouse->fd, POLLIN, 0});
  }
  state = RunState::Running;
  while (!stopping) {
    auto deadline = NoDeadline;
    for (auto &mouse : mice) {
      mouse->tick();
      deadline = std::min(deadline,
                          mouse->buffered ? Clock::now() : mouse->deadline());
    }
    if (waitForInput(fds.data(), fds.size(), deadline) < 0)
      continue;
    if (fds[0].revents & POLLIN)
      wake->drain();
    for (size_t i = 0; i < mice.size() && !stopping; ++i) {
      auto events = fds[i + 1].revents;
      if (events & (POLLERR | POLLHUP | POLLNVAL))
        throw std::runtime_error("Mouse disconnected");
      if (mice[i]->buffered || (events & POLLIN))
        mice[i]->readEvents(stopping);
    }
  }
}

#elif defined(_WIN32)
constexpr const char *BackendName = "Windows mouse hook";
constexpr bool CanSuppressScroll = true;

class WindowsMouse {
  HHOOK hook = nullptr;
  HANDLE timer = nullptr;
  Wheel wheel;
  static thread_local WindowsMouse *instance;
  ClickQueue queue{[](bool down) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    if (SendInput(1, &event, sizeof(event)) != 1)
      throw std::runtime_error(
          "SendInput failed (check target application permissions)");
  }};

  static LRESULT CALLBACK callback(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION) {
      const auto &event = *reinterpret_cast<const MSLLHOOKSTRUCT *>(data);
      if (!(event.flags & LLMHF_INJECTED)) {
        auto &mouse = *instance;
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)
          mouse.queue.physical(message == WM_LBUTTONDOWN);
        if (message == WM_MOUSEWHEEL) {
          auto delta = static_cast<short>(HIWORD(event.mouseData));
          auto steps = mouse.wheel.steps(delta);
          auto direction = options.direction.load();
          if (selected(steps, direction))
            mouse.queue.add(std::abs(steps));
          if (!options.keepScroll && selected(delta, direction))
            return 1;
        }
      }
    }
    return CallNextHookEx(nullptr, code, message, data);
  }

public:
  ~WindowsMouse() {
    queue.cancel();
    if (hook)
      UnhookWindowsHookEx(hook);
    if (timer)
      CloseHandle(timer);
    instance = nullptr;
  }
  void start() {
    instance = this;
    // 0x2 is CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+).
    timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2, TIMER_ALL_ACCESS);
    if (!timer)
      timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    if (!timer)
      throw std::runtime_error("Cannot create click timer");
    queue.physical((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    hook =
        SetWindowsHookExW(WH_MOUSE_LL, callback, GetModuleHandleW(nullptr), 0);
    if (!hook)
      throw std::runtime_error("Cannot install mouse hook");
  }
  void step(const Wake &wake) {
    MSG message{};
    for (int i = 0; i < 128 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);
         ++i) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    queue.tick();
    HANDLE handles[]{wake.fd(), timer};
    DWORD count = 1;
    if (queue.deadline() != NoDeadline) {
      auto remaining = ceil<duration<int64_t, std::ratio<1, 10000000>>>(
                           queue.deadline() - Clock::now())
                           .count();
      LARGE_INTEGER due{};
      due.QuadPart = -std::max<int64_t>(1, remaining);
      if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
        throw std::runtime_error("Cannot set click timer");
      count = 2;
    }
    if (MsgWaitForMultipleObjectsEx(count, handles, INFINITE, QS_ALLINPUT,
                                    MWMO_INPUTAVAILABLE) == WAIT_FAILED)
      throw std::runtime_error("Mouse message wait failed");
  }
};
thread_local WindowsMouse *WindowsMouse::instance = nullptr;

void Engine::run() {
  WindowsMouse mouse;
  mouse.start();
  state = RunState::Running;
  while (!stopping)
    mouse.step(*wake);
}

#elif defined(__APPLE__)
constexpr const char *BackendName = "macOS Quartz event tap";
constexpr bool CanSuppressScroll = true;

class MacMouse {
  static constexpr int64_t EventTag = 0x5343524f4c4c;
  CFMachPortRef tap = nullptr;
  CFRunLoopSourceRef source = nullptr, wakeSource = nullptr;
  CFFileDescriptorRef wakeDescriptor = nullptr;
  bool tapDisabled = false;
  Wheel smoothWheel;
  ClickQueue queue{[](bool down) {
    CGEventRef position = CGEventCreate(nullptr);
    if (!position)
      throw std::runtime_error("Cannot read pointer location");
    CGPoint point = CGEventGetLocation(position);
    CFRelease(position);
    CGEventRef event = CGEventCreateMouseEvent(
        nullptr, down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp, point,
        kCGMouseButtonLeft);
    if (!event)
      throw std::runtime_error("Cannot create mouse event");
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, EventTag);
    CGEventSetIntegerValueField(event, kCGMouseEventClickState, 1);
    CGEventPost(kCGSessionEventTap, event);
    CFRelease(event);
  }};

  static CGEventRef callback(CGEventTapProxy, CGEventType type,
                             CGEventRef event, void *data) {
    auto &mouse = *static_cast<MacMouse *>(data);
    if (type == kCGEventTapDisabledByTimeout ||
        type == kCGEventTapDisabledByUserInput) {
      mouse.tapDisabled = true;
      return event;
    }
    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == EventTag)
      return event;
    if (type == kCGEventLeftMouseDown || type == kCGEventLeftMouseUp)
      mouse.queue.physical(type == kCGEventLeftMouseDown);
    if (type != kCGEventScrollWheel)
      return event;
    auto steps =
        CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1);
    auto delta = steps;
    if (CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous)) {
      int step = options.smoothStep.load();
      if (!step) {
        mouse.smoothWheel.remainder = 0;
        return event;
      }
      delta = CGEventGetIntegerValueField(event,
                                          kCGScrollWheelEventPointDeltaAxis1);
      steps = mouse.smoothWheel.steps(delta, step);
    }
    auto direction = options.direction.load();
    if (selected(steps, direction))
      mouse.queue.add(std::abs(steps));
    if (!selected(delta, direction))
      return event;
    if (options.keepScroll)
      return event;
    // Preserve the horizontal component of a combined wheel event.
    if (CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis2) ||
        CGEventGetIntegerValueField(event,
                                    kCGScrollWheelEventPointDeltaAxis2)) {
      CGEventSetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1, 0);
      CGEventSetIntegerValueField(event, kCGScrollWheelEventFixedPtDeltaAxis1,
                                  0);
      CGEventSetIntegerValueField(event, kCGScrollWheelEventPointDeltaAxis1, 0);
      return event;
    }
    return nullptr;
  }

  static void onWake(CFFileDescriptorRef descriptor, CFOptionFlags,
                     void *data) {
    static_cast<Wake *>(data)->drain();
    CFFileDescriptorEnableCallBacks(descriptor, kCFFileDescriptorReadCallBack);
  }

public:
  ~MacMouse() {
    queue.cancel();
    if (tap)
      CGEventTapEnable(tap, false);
    if (source) {
      CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source,
                            kCFRunLoopDefaultMode);
      CFRelease(source);
    }
    if (tap)
      CFRelease(tap);
    if (wakeSource) {
      CFRunLoopRemoveSource(CFRunLoopGetCurrent(), wakeSource,
                            kCFRunLoopDefaultMode);
      CFRelease(wakeSource);
    }
    if (wakeDescriptor) {
      CFFileDescriptorInvalidate(wakeDescriptor);
      CFRelease(wakeDescriptor);
    }
  }
  void start(Wake &wake) {
    if (!AXIsProcessTrusted())
      throw std::runtime_error(
          "Enable Accessibility permission for ScrollClick");
    queue.physical(CGEventSourceButtonState(kCGEventSourceStateHIDSystemState,
                                            kCGMouseButtonLeft));
    auto mask = CGEventMaskBit(kCGEventScrollWheel) |
                CGEventMaskBit(kCGEventLeftMouseDown) |
                CGEventMaskBit(kCGEventLeftMouseUp);
    tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                           kCGEventTapOptionDefault, mask, callback, this);
    if (!tap)
      throw std::runtime_error("Enable Accessibility and Input Monitoring "
                               "permissions for ScrollClick");
    source = CFMachPortCreateRunLoopSource(nullptr, tap, 0);
    CFFileDescriptorContext context{0, &wake, nullptr, nullptr, nullptr};
    wakeDescriptor =
        CFFileDescriptorCreate(nullptr, wake.fd(), false, onWake, &context);
    if (wakeDescriptor)
      wakeSource =
          CFFileDescriptorCreateRunLoopSource(nullptr, wakeDescriptor, 0);
    if (!source || !wakeSource)
      throw std::runtime_error("Cannot create event run-loop source");
    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), wakeSource,
                       kCFRunLoopDefaultMode);
    CFFileDescriptorEnableCallBacks(wakeDescriptor,
                                    kCFFileDescriptorReadCallBack);
    CGEventTapEnable(tap, true);
  }
  void step() {
    if (tapDisabled) {
      queue.cancel();
      queue.physical(CGEventSourceButtonState(kCGEventSourceStateHIDSystemState,
                                              kCGMouseButtonLeft));
      CGEventTapEnable(tap, true);
      if (!CGEventTapIsEnabled(tap))
        throw std::runtime_error("Mouse event tap was disabled");
      tapDisabled = false;
    }
    queue.tick();
    double timeout =
        queue.deadline() == NoDeadline
            ? 3600.0
            : std::max(
                  0.000001,
                  duration<double>(queue.deadline() - Clock::now()).count());
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, timeout, true);
  }
};

void Engine::run() {
  MacMouse mouse;
  mouse.start(*wake);
  state = RunState::Running;
  while (!stopping)
    mouse.step();
}

#else
constexpr const char *BackendName = "X11 / XInput2 (scroll passthrough)";
constexpr bool CanSuppressScroll = false;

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
    for (int i = 0; i < ScreenCount(display); ++i)
      XISelectEvents(display, RootWindow(display, i), &mask, 1);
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

void Engine::run() {
  XMouse mouse;
  mouse.start();
  state = RunState::Running;
  while (!stopping)
    mouse.step(*wake);
}
#endif

Engine engine;
GtkWidget *enableSwitch, *statusLabel, *countsLabel;
bool updatingSwitch = false;

void setSwitchOff() {
  updatingSwitch = true;
  gtk_switch_set_active(GTK_SWITCH(enableSwitch), FALSE);
  gtk_switch_set_state(GTK_SWITCH(enableSwitch), FALSE);
  updatingSwitch = false;
}

void toggle(GObject *, GParamSpec *, gpointer) {
  if (updatingSwitch)
    return;
  try {
    if (gtk_switch_get_active(GTK_SWITCH(enableSwitch))) {
      engine.start();
      gtk_label_set_text(GTK_LABEL(statusLabel), "Starting…");
    } else {
      engine.stop();
      gtk_label_set_text(GTK_LABEL(statusLabel), "Normal mouse operation");
    }
  } catch (const std::exception &e) {
    setSwitchOff();
    gtk_label_set_text(GTK_LABEL(statusLabel), e.what());
  }
}

gboolean refresh(gpointer) {
  if (gtk_switch_get_active(GTK_SWITCH(enableSwitch))) {
    switch (engine.state.load()) {
    case RunState::Running:
      gtk_label_set_text(GTK_LABEL(statusLabel), "Scroll to click enabled");
      break;
    case RunState::Failed:
    case RunState::Stopped:
      engine.stop();
      setSwitchOff();
      gtk_label_set_text(GTK_LABEL(statusLabel),
                         engine.lastError().empty()
                             ? "Input stopped"
                             : engine.lastError().c_str());
      break;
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

  auto keep = gtk_check_button_new_with_label("Keep normal scrolling");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(keep), !CanSuppressScroll);
  gtk_widget_set_sensitive(keep, CanSuppressScroll);
  gtk_box_pack_start(GTK_BOX(box), keep, FALSE, FALSE, 0);
  g_signal_connect(keep, "toggled",
                   G_CALLBACK(+[](GtkToggleButton *button, gpointer) {
                     options.keepScroll = gtk_toggle_button_get_active(button);
                   }),
                   nullptr);
  auto backend = gtk_label_new(BackendName);
  gtk_style_context_add_class(gtk_widget_get_style_context(backend),
                              "dim-label");
  statusLabel = gtk_label_new("Normal mouse operation");
  gtk_label_set_line_wrap(GTK_LABEL(statusLabel), TRUE);
  countsLabel = gtk_label_new("Notches: 0    Clicks: 0    Dropped: 0");
  gtk_box_pack_start(GTK_BOX(box), backend, FALSE, FALSE, 0);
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
