#include <cassert>
#include <cstring>
#include "config/validation.h"

int main() {
  using provisioning::validEnvelope;
  const char* good = "{\"wifi\":{\"ssid\":\"a{b}\"}}";
  const char* deep = "{\"x\":{\"y\":{\"z\":{}}}}";
  const char* escapedNull = "{\"x\":\"\\u0000\"}";
  const char* unfinished = "{\"x\":\"unterminated}";
  assert(validEnvelope(good, strlen(good)));
  assert(!validEnvelope(deep, strlen(deep)));
  assert(!validEnvelope(escapedNull, strlen(escapedNull)));
  assert(!validEnvelope(unfinished, strlen(unfinished)));
  assert(!validEnvelope("{\"x\":1}\0junk", 12));
}
