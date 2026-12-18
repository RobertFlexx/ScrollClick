#include "engine.hpp"
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace scrollclick {
namespace {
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
          auto direction = options.direction.load();
          auto steps = mouse.wheel.selectedSteps(delta, direction);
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

} // namespace

void runWindows(RunContext &context) {
  auto &wake = context.wake;
  auto &stopping = context.stopping;
  WindowsMouse mouse;
  mouse.start();
  context.running();
  while (!stopping)
    mouse.step(wake);
}

} // namespace scrollclick
