#pragma once

#include "wake.hpp"
#include <memory>
#include <mutex>
#include <thread>

namespace scrollclick {

enum class Backend { Auto, Evdev, X11, Windows, MacOS };
enum class RunState { Stopped, Starting, Running, Failed };

const char *backendName(Backend backend);
bool canSuppressScroll(Backend backend);
bool nativeX11Session();
Backend defaultBackend();

struct RunContext {
  Wake &wake;
  const std::atomic<bool> &stopping;
  std::atomic<RunState> &state;
  std::function<void(std::string)> setStatus;

  void running() { state = RunState::Running; }
};

#ifdef SCROLLCLICK_EVDEV
void runEvdev(RunContext &context);
int diagnoseEvdev();
#endif
#ifdef SCROLLCLICK_X11
void runX11(RunContext &context);
#endif
#ifdef _WIN32
void runWindows(RunContext &context);
#endif
#ifdef __APPLE__
void runMacos(RunContext &context);
#endif

class Engine {
  std::unique_ptr<Wake> wake;
  std::thread worker;
  std::atomic<bool> stopping{false};
  mutable std::mutex statusMutex;
  std::string statusText;

  void run(Backend backend);
  void setStatus(std::string text);

public:
  std::atomic<RunState> state{RunState::Stopped};
  std::atomic<Backend> activeBackend{Backend::Auto};
  ~Engine() { stop(); }

  void notify();
  void stop();
  void start(Backend backend);
  std::string status() const;
};

} // namespace scrollclick
