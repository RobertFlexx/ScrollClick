#pragma once

#include "core.hpp"
#include <cerrno>
#include <stdexcept>
#include <string>
#include <system_error>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace scrollclick {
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
inline void check(int result, const std::string &message) {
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
inline int waitForInput(pollfd *fds, size_t count, Deadline deadline) {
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

} // namespace scrollclick
