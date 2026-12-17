#pragma once

// Named one-shot deadlines on the injected clock (ADR-018). The App learns the
// next deadline through Engine::nextDeadline() and calls processPendingEvents()
// when it is due; the core itself never creates platform timers.

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace pointloom {

enum class TimerKind : uint8_t {
  InteractionSettle,  // 150 ms after the last interaction: draw all points again
  LoadDebounce,       // 80 ms without another file switch: start the pending load
  RotateHold,         // ← / → held for 200 ms: start rotating continuously
  PickTimeout,        // a pick got no answer from the GPU
  PivotMarkerFade,    // the pivot marker starts / finishes fading out
  LoadProgress,       // a load has taken 300 ms: show (and then refresh) its progress
  FolderRefresh,      // the watched folder has been quiet for 0.3 s: refresh it
  Count,
};

class TimerQueue {
 public:
  TimerQueue() { deadlines_.fill(kNone); }

  /// (Re)arms the timer; an existing deadline is replaced.
  void schedule(TimerKind kind, double deadlineSeconds) noexcept {
    deadlines_[index(kind)] = deadlineSeconds;
  }

  void cancel(TimerKind kind) noexcept { deadlines_[index(kind)] = kNone; }

  bool armed(TimerKind kind) const noexcept { return deadlines_[index(kind)] != kNone; }

  /// Earliest absolute deadline, or +infinity when nothing is armed.
  double earliest() const noexcept {
    double best = kNone;
    for (double d : deadlines_) best = d < best ? d : best;
    return best;
  }

  /// Disarms and returns every timer due at `now`, earliest first.
  std::vector<TimerKind> takeDue(double now) {
    std::vector<TimerKind> due;
    for (;;) {
      size_t bestIndex = deadlines_.size();
      double best = kNone;
      for (size_t i = 0; i < deadlines_.size(); ++i) {
        if (deadlines_[i] <= now && deadlines_[i] < best) {
          best = deadlines_[i];
          bestIndex = i;
        }
      }
      if (bestIndex == deadlines_.size()) break;
      deadlines_[bestIndex] = kNone;
      due.push_back(static_cast<TimerKind>(bestIndex));
    }
    return due;
  }

 private:
  static constexpr double kNone = std::numeric_limits<double>::infinity();
  static size_t index(TimerKind kind) noexcept { return static_cast<size_t>(kind); }
  std::array<double, static_cast<size_t>(TimerKind::Count)> deadlines_{};
};

}  // namespace pointloom
