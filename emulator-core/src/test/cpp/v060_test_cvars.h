// CVars for the suites that include production source files: plain variables,
// as cvar.h needs cxxopts and tomlplusplus. Include it before anything else.
#ifndef V060_TEST_CVARS_H_
#define V060_TEST_CVARS_H_

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(_WIN32)
// MinGW has none, and what memory.h allocates with it goes to free().
#undef posix_memalign
#define posix_memalign(out, alignment, size) \
  ((*(out) = std::malloc(size)) ? 0 : ENOMEM)
#endif

#define XENIA_CVAR_H_
#define TEST_CVAR(type, name, value) \
  namespace cvars {                  \
  type name = value;                 \
  }
#define TEST_CVAR_DECLARATION(type, name) \
  namespace cvars {                       \
  extern type name;                       \
  }
#define DECLARE_bool(name) TEST_CVAR_DECLARATION(bool, name)
#define DECLARE_int32(name) TEST_CVAR_DECLARATION(int32_t, name)
#define DECLARE_uint32(name) TEST_CVAR_DECLARATION(uint32_t, name)
#define DECLARE_int64(name) TEST_CVAR_DECLARATION(int64_t, name)
#define DECLARE_uint64(name) TEST_CVAR_DECLARATION(uint64_t, name)
#define DECLARE_double(name) TEST_CVAR_DECLARATION(double, name)
#define DECLARE_string(name) TEST_CVAR_DECLARATION(std::string, name)
#define DECLARE_path(name) TEST_CVAR_DECLARATION(std::filesystem::path, name)
#define DEFINE_bool(name, value, description, category) \
  TEST_CVAR(bool, name, value)
#define DEFINE_transient_bool(name, value, description, category) \
  TEST_CVAR(bool, name, value)
#define DEFINE_int32(name, value, description, category) \
  TEST_CVAR(int32_t, name, value)
#define DEFINE_uint32(name, value, description, category) \
  TEST_CVAR(uint32_t, name, value)
#define DEFINE_string(name, value, description, category) \
  TEST_CVAR(std::string, name, value)
#define DEFINE_path(name, value, description, category) \
  TEST_CVAR(std::filesystem::path, name, value)

#endif  // V060_TEST_CVARS_H_
