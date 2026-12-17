// futuro.cc - FUTURO.EXE: std::promise/std::future e condition_variable entre
// threads, como o Shell::CreateShellOnPlatformThread do engine faz (a thread
// principal espera futures que outras threads preenchem). Grava FUTURO.LOG.
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <future>
#include <mutex>
#include <thread>

static FILE* g_log;
static std::mutex g_mu;
static void diz(const char* s, int v = -1) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (v >= 0) {
    std::printf("%s %d\n", s, v);
    std::fprintf(g_log, "%s %d\n", s, v);
  } else {
    std::printf("%s\n", s);
    std::fprintf(g_log, "%s\n", s);
  }
  std::fflush(stdout);
  std::fflush(g_log);
}

int main(int argc, char** argv) {
  g_log = std::fopen(argc > 1 ? argv[1] : "D:\\TEMP\\FLUT\\FUTURO.LOG", "w");
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(20));
    diz("VIGIA: 20 s, travou");
    std::_Exit(3);
  }).detach();

  // 1. promise preenchida por outra thread enquanto a principal espera
  for (int i = 0; i < 50; i++) {
    std::promise<int> p;
    auto f = p.get_future();
    std::thread t([&p, i] {
      if (i % 2) std::this_thread::sleep_for(std::chrono::milliseconds(2));
      p.set_value(i);
    });
    int v = f.get();
    t.join();
    if (v != i) diz("valor errado", v);
  }
  diz("1. promise/future x50: ok");

  // 2. cadeia: A espera B, B espera C, a principal espera A
  {
    std::promise<int> pa, pb, pc;
    auto fa = pa.get_future();
    auto fb = pb.get_future();
    auto fc = pc.get_future();
    std::thread a([&] { pa.set_value(fb.get() + 1); });
    std::thread b([&] { pb.set_value(fc.get() + 1); });
    std::thread c([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      pc.set_value(1);
    });
    diz("2. cadeia de futures:", fa.get());
    a.join();
    b.join();
    c.join();
  }

  // 3. condition_variable com wait_for
  {
    std::mutex m;
    std::condition_variable cv;
    bool pronto = false;
    std::thread t([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      std::lock_guard<std::mutex> lk(m);
      pronto = true;
      cv.notify_all();
    });
    std::unique_lock<std::mutex> lk(m);
    bool ok = cv.wait_for(lk, std::chrono::seconds(5), [&] { return pronto; });
    lk.unlock();
    t.join();
    diz(ok ? "3. condition_variable::wait_for: ok" : "3. wait_for estourou");
  }
  diz("FIM");
  return 0;
}
