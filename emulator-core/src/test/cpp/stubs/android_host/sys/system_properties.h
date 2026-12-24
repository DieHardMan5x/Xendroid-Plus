// The system properties of the suites that build the Android code of the core on
// a PC: none is set.
#pragma once

#define PROP_VALUE_MAX 92

inline int __system_property_get(const char*, char* value) {
  value[0] = '\0';
  return 0;
}
