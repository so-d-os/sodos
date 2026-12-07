#include <mutex>
#include <thread>
#include <future>
#include <vector>
#include <stdio.h>
template <typename F> void RunThreads(F fun, unsigned threads) {
  if (threads <= 1) { fun(); return; }
  std::vector<std::future<void>> futures(threads);
  for (unsigned th = 0; th < threads; th++) futures[th] = std::async(std::launch::async, fun);
  for (std::future<void> &f : futures) f.wait();
}
int main() {
  std::mutex m;
  int n = 0;
  { std::lock_guard<std::mutex> g(m); n++; }
  { std::unique_lock<std::mutex> g(m, std::defer_lock); g.lock(); n++; }
  RunThreads([&n]() { n += 10; }, 3);
  std::future<int> f = std::async([] { return 7; });
  printf("%d %d %u\n", n, f.get(), std::thread::hardware_concurrency());
  return 0;
}
