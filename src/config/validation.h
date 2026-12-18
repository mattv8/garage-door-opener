#pragma once
#include <cstddef>

namespace provisioning {
inline bool validEnvelope(const char* text, size_t size) {
  if (!text || !size || size > 16384) return false;
  char stack[3];
  size_t depth = 0;
  bool quoted = false;
  for (size_t i = 0; i < size; ++i) {
    unsigned char ch = static_cast<unsigned char>(text[i]);
    if (!ch || (ch < 0x20 && ch != '\t' && ch != '\r' && ch != '\n')) return false;
    if (quoted) {
      if (ch < 0x20) return false;
      if (ch == '\\') {
        if (++i >= size || !text[i]) return false;
        if (text[i] == 'u' && i + 4 < size && text[i+1] == '0' &&
            text[i+2] == '0' && text[i+3] == '0' && text[i+4] == '0') return false;
      } else if (ch == '"') quoted = false;
    } else if (ch == '"') {
      quoted = true;
    } else if (ch == '{' || ch == '[') {
      if (depth == sizeof(stack)) return false;
      stack[depth++] = ch;
    } else if (ch == '}' || ch == ']') {
      if (!depth || stack[--depth] != (ch == '}' ? '{' : '[')) return false;
    }
  }
  return !quoted && depth == 0;
}
}
