// What vulkan_xcb.h needs, for the Linux hosts without the headers of XCB: the
// tests include the Vulkan code of the emulator, and never open a window.
#ifndef XENIA_TEST_STUBS_XCB_XCB_H_
#define XENIA_TEST_STUBS_XCB_XCB_H_

#include <cstdint>

typedef struct xcb_connection_t xcb_connection_t;
typedef uint32_t xcb_window_t;
typedef uint32_t xcb_visualid_t;

#endif  // XENIA_TEST_STUBS_XCB_XCB_H_
