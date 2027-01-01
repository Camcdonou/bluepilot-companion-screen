// Four that draw side by side, one for each processor.
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

class Team {
 public:
  Team() { for (int i = 1; i < N; i++) hands[i] = std::thread([this, i] { work(i); }); }
  ~Team() {
    { std::lock_guard<std::mutex> l(m); quit = true; round++; }
    go.notify_all();
    for (int i = 1; i < N; i++) hands[i].join();
  }
  void run(int x0, int x1, const std::function<void(int, int)>& f) {
    { std::lock_guard<std::mutex> l(m); job = &f; a = x0; b = x1; left = N - 1; round++; }
    go.notify_all();
    part(0);
    std::unique_lock<std::mutex> l(m);
    done.wait(l, [this] { return left == 0; });
  }
 private:
  static const int N = 4;  // one for each processor
  void part(int i) { (*job)(a + (b - a) * i / N, a + (b - a) * (i + 1) / N); }
  void work(int i) {
    for (unsigned seen = 0;;) {
      { std::unique_lock<std::mutex> l(m); go.wait(l, [&] { return round != seen; }); seen = round; if (quit) return; }
      part(i);
      { std::lock_guard<std::mutex> l(m); left--; }
      done.notify_one();
    }
  }
  std::thread hands[N];
  std::mutex m;
  std::condition_variable go, done;
  const std::function<void(int, int)>* job = nullptr;
  int a = 0, b = 0, left = 0;
  unsigned round = 0;
  bool quit = false;
};
Team& team();  // draws one thing at a time
