#include "engine.hpp"
#include <ApplicationServices/ApplicationServices.h>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace scrollclick {
namespace {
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
    auto direction = options.direction.load();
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
      steps = mouse.smoothWheel.selectedSteps(delta, direction, step);
    }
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

} // namespace

void runMacos(RunContext &context) {
  auto &wake = context.wake;
  auto &stopping = context.stopping;
  MacMouse mouse;
  mouse.start(wake);
  context.running();
  while (!stopping)
    mouse.step();
}

} // namespace scrollclick
