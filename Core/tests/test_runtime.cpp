// Timers, event queue, notifier and worker pool. No sleeping: time comes from
// ManualClock and threads are synchronised explicitly (ADR-018).

#include <catch_amalgamated.hpp>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "pointloom/Clock.hpp"
#include "runtime/EventQueue.hpp"
#include "runtime/Notifier.hpp"
#include "runtime/TaskRunner.hpp"
#include "runtime/TimerQueue.hpp"

using namespace pointloom;

TEST_CASE("manual clock only moves when told", "[runtime]") {
  ManualClock clock(10.0);
  REQUIRE(clock.nowSeconds() == 10.0);
  clock.advance(0.25);
  REQUIRE(clock.nowSeconds() == 10.25);
  clock.set(3.0);
  REQUIRE(clock.nowSeconds() == 3.0);
}

TEST_CASE("timer queue fires due timers once, earliest first", "[runtime]") {
  TimerQueue timers;
  REQUIRE(std::isinf(timers.earliest()));
  timers.schedule(TimerKind::InteractionSettle, 5.0);
  REQUIRE(timers.armed(TimerKind::InteractionSettle));
  REQUIRE(timers.earliest() == 5.0);
  REQUIRE(timers.takeDue(4.999).empty());
  timers.schedule(TimerKind::InteractionSettle, 6.0);  // re-arming replaces
  REQUIRE(timers.takeDue(5.5).empty());
  const auto due = timers.takeDue(6.0);
  REQUIRE(due.size() == 1);
  REQUIRE(due[0] == TimerKind::InteractionSettle);
  REQUIRE_FALSE(timers.armed(TimerKind::InteractionSettle));
  REQUIRE(timers.takeDue(100.0).empty());

  timers.schedule(TimerKind::InteractionSettle, 1.0);
  timers.cancel(TimerKind::InteractionSettle);
  REQUIRE(timers.takeDue(2.0).empty());
}

TEST_CASE("event queue keeps FIFO order across threads and pops in bounded batches", "[runtime]") {
  EventQueue<int> q;
  REQUIRE(q.push(1));
  REQUIRE_FALSE(q.push(2));

  constexpr int kThreads = 4, kPerThread = 2500;
  std::vector<std::thread> producers;
  for (int t = 0; t < kThreads; ++t) {
    producers.emplace_back([&q, t] {
      for (int i = 0; i < kPerThread; ++i) q.push(1000 + t * kPerThread + i);
    });
  }
  for (auto& th : producers) th.join();
  REQUIRE(q.size() == 2 + kThreads * kPerThread);

  auto batch = q.popBatch(64);
  REQUIRE(batch.size() == 64);
  REQUIRE(batch[0] == 1);
  REQUIRE(batch[1] == 2);
  auto rest = q.drainAll();
  REQUIRE(rest.size() == 2 + kThreads * kPerThread - 64);
  REQUIRE(q.empty());
}

namespace {
struct CallbackLog {
  std::atomic<int> pending{0};
  std::atomic<int> redraw{0};
  std::atomic<bool> inside{false};
};
void logCallback(void* ctx, EventKind kind) {
  auto* log = static_cast<CallbackLog*>(ctx);
  log->inside.store(true);
  if (kind == EventKind::PendingWork) log->pending.fetch_add(1);
  if (kind == EventKind::NeedsRedraw) log->redraw.fetch_add(1);
  log->inside.store(false);
}
}  // namespace

TEST_CASE("notifier coalesces PendingWork until processing begins", "[runtime]") {
  Notifier n;
  CallbackLog log;
  n.set(&logCallback, &log);
  n.signalPendingWork();
  n.signalPendingWork();
  n.signalPendingWork();
  REQUIRE(log.pending == 1);
  n.beginProcessing();
  n.signalPendingWork();
  REQUIRE(log.pending == 2);
  n.signal(EventKind::NeedsRedraw);
  REQUIRE(log.redraw == 1);
}

TEST_CASE("a PendingWork signal without a callback does not block later signals", "[runtime]") {
  Notifier n;
  n.signalPendingWork();  // nobody listening
  CallbackLog log;
  n.set(&logCallback, &log);
  n.signalPendingWork();
  REQUIRE(log.pending == 1);
}

TEST_CASE("clearing the callback is a barrier against concurrent signals", "[runtime]") {
  // Background threads keep signalling while the main thread clears the
  // callback. After set(nullptr) returns, the callback must never run again,
  // so the context could be freed safely.
  for (int round = 0; round < 50; ++round) {
    Notifier n;
    auto log = std::make_unique<CallbackLog>();
    n.set(&logCallback, log.get());
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 3; ++t) {
      threads.emplace_back([&] {
        while (!stop.load()) {
          n.signal(EventKind::NeedsRedraw);
          n.beginProcessing();
          n.signalPendingWork();
        }
      });
    }
    while (log->redraw.load() < 10) std::this_thread::yield();
    n.set(nullptr, nullptr);
    const int redrawAtStop = log->redraw.load();
    REQUIRE_FALSE(log->inside.load());
    for (int spin = 0; spin < 2000; ++spin) std::this_thread::yield();
    REQUIRE(log->redraw.load() == redrawAtStop);
    stop.store(true);
    for (auto& th : threads) th.join();
  }
}

TEST_CASE("task runner runs jobs on worker threads and joins on shutdown", "[runtime]") {
  TaskRunner runner(2);
  std::mutex m;
  std::condition_variable cv;
  int done = 0;
  const auto mainId = std::this_thread::get_id();
  std::atomic<bool> ranOnWorker{true};
  for (int i = 0; i < 20; ++i) {
    REQUIRE(runner.submit([&] {
      if (std::this_thread::get_id() == mainId) ranOnWorker = false;
      std::lock_guard<std::mutex> lock(m);
      ++done;
      cv.notify_all();
    }));
  }
  {
    std::unique_lock<std::mutex> lock(m);
    cv.wait(lock, [&] { return done == 20; });
  }
  REQUIRE(ranOnWorker);
  runner.shutdown();
  REQUIRE_FALSE(runner.submit([] {}));
}

TEST_CASE("task runner drops queued jobs on shutdown without running them", "[runtime]") {
  TaskRunner runner(1);
  std::mutex gate;
  std::unique_lock<std::mutex> hold(gate);
  std::atomic<bool> started{false};
  std::atomic<int> laterRuns{0};
  auto blocker = [&] {
    started = true;
    std::lock_guard<std::mutex> wait(gate);  // blocks until the main thread releases
  };
  REQUIRE(runner.submit(blocker));
  while (!started) std::this_thread::yield();
  for (int i = 0; i < 5; ++i) REQUIRE(runner.submit([&] { laterRuns++; }));
  std::thread stopper([&] { runner.shutdown(); });
  while (!runner.stopping()) std::this_thread::yield();  // queued jobs are dropped by now
  hold.unlock();
  stopper.join();
  REQUIRE(laterRuns == 0);
}
