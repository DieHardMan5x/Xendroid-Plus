#ifndef STUB_CVAR_H_
#define STUB_CVAR_H_
#define DEFINE_bool(name, value, description, category) \
  namespace cvars {                                     \
  bool name = (value);                                  \
  }
#define DECLARE_bool(name) \
  namespace cvars {        \
  extern bool name;        \
  }
#endif
