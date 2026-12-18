#include <cassert>
#include <cstdint>
#include "control/pulse_state.h"

int main() {
  relay::PulseState state;
  assert(!state.ready());
  assert(!state.start(0, 250));
  state.initialize();
  assert(!state.ready());
  assert(state.inhibit(0));
  assert(!state.inhibit(0));
  state.release();
  assert(!state.ready());
  assert(state.inhibit(0));
  state.resume();
  assert(!state.ready());
  state.release();
  assert(state.ready());
  assert(state.start(100, 250));
  assert(state.ready());
  assert(!state.inhibit(350));
  assert(!state.start(350, 250));
  assert(state.inhibit(351));
  assert(!state.ready());
  state.resume();
  assert(!state.ready());
  state.release();
  assert(!state.start(2350, 250));
  assert(state.start(2351, 2200));
  assert(!state.inhibit(4551));
  assert(state.inhibit(4552));
  state.release();
  assert(!state.start(6551, 250));
  assert(state.start(6552, 250));
  relay::PulseState wrapped;
  wrapped.initialize(); wrapped.resume();
  assert(wrapped.start(UINT32_MAX - 100, 250));
  assert(!wrapped.inhibit(149));
  assert(wrapped.inhibit(150));
  wrapped.release();
  assert(!wrapped.start(2149, 250));
  assert(wrapped.start(2150, 250));

  relay::PulseState rate;
  rate.initialize(); rate.resume();
  for (uint32_t i = 0; i < 6; ++i) assert(rate.start(i * 3000, 250));
  assert(!rate.start(60000, 250));
  assert(rate.start(60001, 250));
  assert(!rate.start(63000, 250));
  assert(rate.start(63001, 250));

  relay::PulseState rateWrap;
  rateWrap.initialize(); rateWrap.resume();
  const uint32_t base = UINT32_MAX - 10000;
  for (uint32_t i = 0; i < 6; ++i) assert(rateWrap.start(base + i * 3000, 250));
  assert(!rateWrap.start(base + 60000, 250));
  assert(rateWrap.start(base + 60001, 250));

  relay::PulseState delayed;
  delayed.initialize(); delayed.resume();
  assert(delayed.start(0, 250));
  delayed.setStart(100);
  for (uint32_t i = 1; i < 6; ++i) assert(delayed.start(100 + i * 3000, 250));
  assert(!delayed.start(60100, 250));
  assert(delayed.start(60101, 250));
}
