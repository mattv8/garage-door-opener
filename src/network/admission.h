#pragma once

namespace admission {
template <typename Mutex>
class Lock {
 public:
  explicit Lock(Mutex& mutex) : mutex_(mutex) { mutex_.lock(); }
  ~Lock() { mutex_.unlock(); }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
 private:
  Mutex& mutex_;
};

template <typename Mutex, typename Check, typename Press>
bool press(Mutex& mutex, Check check, Press pressRelay) {
  Lock<Mutex> lock(mutex);
  return check() && pressRelay();
}

template <typename Mutex, typename Invalidate>
void invalidate(Mutex& mutex, Invalidate invalidateState) {
  Lock<Mutex> lock(mutex);
  invalidateState();
}
}
