#pragma once

// pollfd for the Windows build. Descriptors are event HANDLEs, as in GPollFD; the main loop waits with g_poll().

#include <cstdint>

struct pollfd {
  std::int64_t fd;
  short events;
  short revents;
};

// The values of GIOCondition, so sources can pass them through.
#define POLLIN 0x0001
#define POLLOUT 0x0004
#define POLLERR 0x0008
#define POLLHUP 0x0010
#define POLLNVAL 0x0020
