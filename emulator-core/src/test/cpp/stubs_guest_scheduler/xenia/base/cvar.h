#ifndef STUB_CVAR_H_
#define STUB_CVAR_H_
#include <cstdint>
#define STUB_DEFINE_CVAR(type, name, value) \
  namespace cvars {                         \
  type name = (value);                      \
  }
#define STUB_DECLARE_CVAR(type, name) \
  namespace cvars {                   \
  extern type name;                   \
  }
#define DEFINE_bool(name, value, description, category) \
  STUB_DEFINE_CVAR(bool, name, value)
#define DEFINE_int32(name, value, description, category) \
  STUB_DEFINE_CVAR(int32_t, name, value)
#define DEFINE_uint32(name, value, description, category) \
  STUB_DEFINE_CVAR(uint32_t, name, value)
#define DECLARE_bool(name) STUB_DECLARE_CVAR(bool, name)
#define DECLARE_int32(name) STUB_DECLARE_CVAR(int32_t, name)
#define DECLARE_uint32(name) STUB_DECLARE_CVAR(uint32_t, name)
#endif
