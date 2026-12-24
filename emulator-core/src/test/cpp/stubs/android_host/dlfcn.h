// The dynamic loader of the suites that build the Android code of the core on a
// PC: each suite defines these functions. MinGW has no dlfcn.h.
#pragma once

#define RTLD_NOW 2
#define RTLD_LOCAL 0

void* TestDlopen(const char* name, int flags);
void* TestDlsym(void* library, const char* name);
int TestDlclose(void* library);
const char* TestDlerror();

#define dlopen TestDlopen
#define dlsym TestDlsym
#define dlclose TestDlclose
#define dlerror TestDlerror
