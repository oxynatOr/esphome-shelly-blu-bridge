// Host-test stub for esphome/core/helpers.h: just the callback manager and the mutex the bridge parts use.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <utility>
#include <vector>

namespace esphome {

// Not a lock, the tests have one thread; but a lock taken twice hangs on the device, so it ends the test here.
class Mutex {
 public:
  void lock() {
    if (this->locked_) {
      std::printf("FAIL: mutex locked twice\n");
      std::exit(1);
    }
    this->locked_ = true;
  }
  void unlock() { this->locked_ = false; }
  bool locked() const { return this->locked_; }

 protected:
  bool locked_{false};
};
class LockGuard {
 public:
  LockGuard(Mutex &mutex) : mutex_(mutex) { this->mutex_.lock(); }
  ~LockGuard() { this->mutex_.unlock(); }

 protected:
  Mutex &mutex_;
};

template<typename Sig> class LazyCallbackManager;
template<typename... Ts> class LazyCallbackManager<void(Ts...)> {
 public:
  template<typename F> void add(F &&cb) { this->callbacks_.emplace_back(std::forward<F>(cb)); }
  void call(Ts... args) {
    for (auto &cb : this->callbacks_)
      cb(args...);
  }

 protected:
  std::vector<std::function<void(Ts...)>> callbacks_;
};

}  // namespace esphome
