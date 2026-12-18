#include "network/command.h"
#include "network/reconnect_guard.h"
#include "network/admission.h"
#include "ota/releases.h"
#include <atomic>
#include <cassert>
#include <cstring>
#include <mutex>
#include <thread>

void testAdmissionOrdering() {
  std::mutex mutex;
  bool valid = true;
  bool pressed = false;
  std::atomic<bool> checking{false};
  std::atomic<bool> release{false};
  std::thread command([&] {
    assert(admission::press(mutex, [&] {
      checking = true;
      while (!release.load()) std::this_thread::yield();
      return valid;
    }, [&] { pressed = true; return true; }));
  });
  while (!checking.load()) std::this_thread::yield();
  std::thread dropout([&] {
    admission::invalidate(mutex, [&] { assert(pressed); valid = false; });
  });
  release = true;
  command.join();
  dropout.join();
  assert(!admission::press(mutex, [&] { return valid; }, [&] {
    assert(false);
    return true;
  }));
  admission::invalidate(mutex, [&] { valid = true; });
  admission::invalidate(mutex, [&] { valid = false; });
  assert(!admission::press(mutex, [&] { return valid; }, [&] { return true; }));
}

int main() {
  testAdmissionOrdering();
  reconnect_guard::Guard guard;
  assert(!guard.ready(5000));
  guard.subscribed(100);
  assert(!guard.ready(99));
  assert(!guard.ready(3099));
  assert(guard.ready(3100));
  guard.reset();
  assert(!guard.ready(10000));
  guard.subscribed(10000);
  assert(!guard.ready(12999));
  assert(guard.ready(13000));
  guard.subscribed(UINT32_MAX - 1000);
  assert(!guard.ready(1998));
  assert(guard.ready(1999));
  const char granted[] = {0};
  const char refused[] = {static_cast<char>(0x80)};
  assert(reconnect_guard::accepted(granted, 1));
  assert(!reconnect_guard::accepted(refused, 1));
  assert(!reconnect_guard::accepted(nullptr, 1));
  assert(!reconnect_guard::accepted(granted, 0));
  using relay_command::parse;
  const char* topic = "garage/controller/command/door";
  assert(std::strcmp(parse(topic, std::strlen(topic), "PRESS", 5, 5, 0, false), "door") == 0);
  assert(parse(topic, std::strlen(topic), "PRESS", 5, 5, 0, true) == nullptr);
  assert(parse(topic, std::strlen(topic), "PRESS", 5, 6, 0, false) == nullptr);
  assert(parse(topic, std::strlen(topic), "PRESS", 5, 5, 1, false) == nullptr);
  assert(parse(topic, std::strlen(topic), "press", 5, 5, 0, false) == nullptr);
  assert(parse(topic, std::strlen(topic) - 1, "PRESS", 5, 5, 0, false) == nullptr);
  const char* light = "garage/controller/command/light";
  const char* lock = "garage/controller/command/lock";
  assert(std::strcmp(parse(light, std::strlen(light), "PRESS", 5, 5, 0, false), "light") == 0);
  assert(std::strcmp(parse(lock, std::strlen(lock), "PRESS", 5, 5, 0, false), "lock") == 0);
  assert(parse(nullptr, 0, "PRESS", 5, 5, 0, false) == nullptr);
  const char* update = "garage/controller/command/update";
  char version[32]{};
  const char* payload = "INSTALL:1.2.3";
  assert(update_command::parse(update, std::strlen(update), payload, 13, 13, 0, false, 0, version));
  assert(std::strcmp(version, "1.2.3") == 0);
  assert(releases::matchesCandidate(version, "1.2.3"));
  assert(!releases::matchesCandidate(version, "1.2.4"));
  assert(!releases::matchesCandidate(nullptr, "1.2.3"));
  assert(!update_command::parse(update, std::strlen(update), payload, 13, 13, 0, true, 0, version));
  assert(!update_command::parse(update, std::strlen(update), payload, 13, 14, 0, false, 0, version));
  assert(!update_command::parse(update, std::strlen(update), payload, 13, 13, 1, false, 0, version));
  assert(!update_command::parse(update, std::strlen(update), payload, 13, 13, 0, false, 1, version));
  assert(!update_command::parse(update, std::strlen(update), "INSTALL", 7, 7, 0, false, 0, version));
  assert(!update_command::parse(update, std::strlen(update), "INSTALL:1.2.x", 13, 13, 0, false, 0, version));
  assert(!update_command::parse(update, std::strlen(update), "INSTALL:1.2.3/x", 15, 15, 0, false, 0, version));
  const char embedded[] = "INSTALL:1.2.3\0x";
  assert(!update_command::parse(update, std::strlen(update), embedded, sizeof(embedded) - 1,
                                sizeof(embedded) - 1, 0, false, 0, version));
  assert(!update_command::parse(update, std::strlen(update), "INSTALL:01.2.3", 14, 14, 0, false, 0, version));
  assert(!update_command::parse(topic, std::strlen(topic), payload, 13, 13, 0, false, 0, version));
  assert(!update_command::parse(nullptr, 0, nullptr, 0, 0, 0, false, 0, version));
}
