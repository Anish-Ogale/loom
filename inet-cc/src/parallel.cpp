// The rules of rules.h, run by several threads.
#include "rules.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>

namespace {

// Blocks a thread runs before it may give work away. Moving work costs about as
// much as hundreds of steps, and a loop has nothing worth moving.
uint64_t shareAfter = 4096; // INETCC_SHARE=1 makes tests share at every step

// Work is only shared when someone has none: the oldest entries of a busy
// thread's stack, which tend to be the largest pieces.
struct Exchange {
  unsigned threads = 1;
  std::mutex lock;
  std::condition_variable wake;
  std::deque<Redex> queue;
  unsigned waiting = 0;
  // Busy threads read `wanted` all the time, so it has a cache line of its own.
  alignas(128) std::atomic<bool> wanted{false};
  alignas(128) std::atomic<bool> ready{false}, done{false};
  void update() {
    wanted.store(waiting > 0 && queue.empty(), std::memory_order_relaxed);
    ready.store(!queue.empty(), std::memory_order_relaxed);
  }
  bool take(std::vector<Redex> &into) {
    std::unique_lock g(lock);
    waiting++;
    for (;;) {
      if (!queue.empty()) {
        into.push_back(queue.front());
        queue.pop_front();
        waiting--;
        update();
        return true;
      }
      if (waiting == threads) done = true, wake.notify_all();
      if (done) return false;
      update();
      g.unlock();
      for (int i = 0; i < 2000 && !ready.load(std::memory_order_relaxed) && !done.load(std::memory_order_relaxed); i++) std::this_thread::yield();
      g.lock();
      if (queue.empty() && !done && waiting < threads) wake.wait_for(g, std::chrono::milliseconds(1));
    }
  }
};

struct alignas(128) Worker : Rules<Worker, true> { // on cache lines of its own, buffers included
  Exchange &work;
  uint64_t steps = 0;
  Worker(const Book &b, Exchange &x, Memory<Node> &n, Memory<Cell> &w) : Rules(b, n, w), work(x) {}

  bool hungry() { return work.wanted.load(std::memory_order_relaxed); }
  void tick() {
    if (++steps >= shareAfter && hungry()) share();
  }
  void share() {
    steps = 0;
    size_t give = (stack.size() + 1) / 2; // the block being run stays here
    if (!give) return;
    std::lock_guard g(work.lock);
    if (!work.queue.empty() || !work.waiting) return;
    work.queue.insert(work.queue.end(), stack.begin(), stack.begin() + give);
    stack.erase(stack.begin(), stack.begin() + give);
    before -= std::min(before, give);
    work.update();
    work.wake.notify_all();
  }
  void run() {
    while (!stack.empty() || work.take(stack)) {
      next();
      if (stack.size() > 1) tick(); // keep one: nothing else is running here now
    }
  }
};
} // namespace

int64_t runParallel(const Book &book, const std::vector<int64_t> &args, uint64_t maxNodes, unsigned threads, Stats &st) {
  static_assert(sizeof(Cell) == 8 && Cell::is_always_lock_free);
  Memory<Node> nodes(maxNodes);
  Memory<Cell> wires(maxNodes);
  if (auto *e = std::getenv("INETCC_SHARE")) shareAfter = std::strtoull(e, nullptr, 10);
  Exchange work;
  work.threads = threads;
  std::vector<std::unique_ptr<Worker>> all;
  for (unsigned i = 0; i < threads; i++) all.emplace_back(new Worker(book, work, nodes, wires));
  Port result = all[0]->start(args);

  std::vector<std::thread> pool;
  for (unsigned i = 1; i < threads; i++) pool.emplace_back([&, i] { all[i]->run(); });
  all[0]->run();
  for (auto &t : pool) t.join();

  std::vector<Rules<Worker, true> *> parts;
  for (auto &w : all) parts.push_back(&w->base());
  return finish(*all[0], result, parts, st);
}
