#pragma once

// eventfd as a manual-reset event. Handles fit in 32 bits, also in 64-bit processes.

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

#define EFD_NONBLOCK 0
#define EFD_CLOEXEC 0

int eventfd(unsigned int initial, int flags);
void closeEventFd(int fd);
// More exact matches than the C runtime's void* versions, so eventfd users read and write as usual.
ssize_t read(int fd, std::uint64_t* value, std::size_t size);
ssize_t write(int fd, const std::uint64_t* value, std::size_t size);
