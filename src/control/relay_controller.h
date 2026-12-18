#pragma once

namespace relay {
bool begin();
bool press(const char* name);
bool inhibit();
void release();
void resume();
bool ready();
}  // namespace relay
