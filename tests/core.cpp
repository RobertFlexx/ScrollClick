#include "core.hpp"

#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace scrollclick;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

int main() {
  try {
    Wheel wheel;
    require(wheel.selectedSteps(60, Direction::Both) == 0, "Partial notch counted early");
    require(wheel.selectedSteps(60, Direction::Both) == 1, "Partial notches lost");
    require(wheel.selectedSteps(-60, Direction::Up) == 0, "Rejected direction counted");
    require(wheel.selectedSteps(120, Direction::Up) == 1, "Rejected movement canceled a selected notch");
    require(wheel.selectedSteps(60, Direction::Up) == 0, "Partial notch counted early");
    require(wheel.selectedSteps(-120, Direction::Down) == -1, "Direction change retained stale movement");
    require(wheel.selectedSteps(2, Direction::Both, 1) == 2, "Legacy wheel conversion failed");

    std::vector<bool> events;
    ClickQueue queue([&](bool down) { events.push_back(down); });
    options.queueLimit = 2;
    options.multiplier = 2;
    queue.add(2);
    require(stats.notches == 2 && stats.dropped == 2, "Queue limit/multiplier incorrect");
    queue.physical(true);
    queue.tick();
    require(events.empty(), "Click injected during physical hold");
    queue.physical(false);
    std::this_thread::sleep_for(milliseconds(options.gapMs.load() + 2));
    queue.tick();
    require(events == std::vector<bool>{true}, "Queued press missing");
    queue.cancel();
    require(events == (std::vector<bool>{true, false}), "Cancel did not release button");
    require(stats.clicks == 1 && stats.dropped == 3, "Cancel statistics incorrect");
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
