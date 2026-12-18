#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>

namespace scrollclick {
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
};
extern Options options;

struct Statistics {
  std::atomic<uint64_t> notches{0}, clicks{0}, dropped{0};
  void reset() { notches = clicks = dropped = 0; }
};
extern Statistics stats;

inline bool selected(int64_t delta, Direction direction) {
  return delta != 0 && (direction == Direction::Both ||
                        (delta > 0 ? direction == Direction::Up
                                   : direction == Direction::Down));
}

// Keep partial high-resolution wheel movement between reports.
struct Wheel {
  int64_t remainder = 0;
  int units = 120;
  Direction direction = Direction::Both;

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

  int64_t selectedSteps(int64_t delta, Direction newDirection, int step = 120) {
    if (newDirection != direction) {
      remainder = 0;
      direction = newDirection;
    }
    if (!selected(delta, direction)) {
      if (delta)
        remainder = 0;
      return 0;
    }
    return steps(delta, step);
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

} // namespace scrollclick
