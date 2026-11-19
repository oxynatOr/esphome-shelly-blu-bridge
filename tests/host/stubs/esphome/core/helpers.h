// Host-test stub for esphome/core/helpers.h: just the callback manager the bridge parts use.
#pragma once

#include <functional>
#include <utility>
#include <vector>

namespace esphome {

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
