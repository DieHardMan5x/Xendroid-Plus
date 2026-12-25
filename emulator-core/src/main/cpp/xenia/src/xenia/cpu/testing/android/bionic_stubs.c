// Minimal liblog and libandroid stubs for the static Android ARM64 JIT test executable.
// Allows xenia-cpu-tests to run directly on a Linux kernel under qemu-aarch64-static.
#define _GNU_SOURCE
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

int __android_log_write(int p, const char* t, const char* m) {
  if (p >= 6) {
    fprintf(stderr, "[%s] %s\n", t ? t : "", m ? m : "");
  }
  return 1;
}

int __android_log_buf_write(int b, int p, const char* t, const char* m) {
  (void)b;
  return __android_log_write(p, t, m);
}

int __android_log_vprint(int p, const char* t, const char* f, va_list a) {
  if (p >= 6) {
    fprintf(stderr, "[%s] ", t ? t : "");
    vfprintf(stderr, f, a);
    fputc('\n', stderr);
  }
  return 1;
}

int __android_log_print(int p, const char* t, const char* f, ...) {
  va_list a;
  va_start(a, f);
  int r = __android_log_vprint(p, t, f, a);
  va_end(a);
  return r;
}

void __android_log_assert(const char* c, const char* t, const char* f, ...) {
  fprintf(stderr, "ASSERT [%s] %s ", t ? t : "", c ? c : "");
  if (f) {
    va_list a;
    va_start(a, f);
    vfprintf(stderr, f, a);
    va_end(a);
  }
  abort();
}

int ASharedMemory_create(const char* n, size_t s) {
  int fd = (int)syscall(__NR_memfd_create, n ? n : "x", 1u);
  if (fd >= 0) {
    ftruncate(fd, (off_t)s);
  }
  return fd;
}

// Only the frame generation of the Vulkan presenter asks for one.
int AHardwareBuffer_allocate(const void* desc, void** out) {
  (void)desc;
  *out = NULL;
  return -1;
}

void AHardwareBuffer_release(void* buffer) { (void)buffer; }

// The static libdl of the NDK does not have it. Only the direct Mesa route calls
// it, and no test opens a driver.
void* android_dlopen_ext(const char* name, int flags, const void* info) {
  (void)name;
  (void)flags;
  (void)info;
  return NULL;
}
