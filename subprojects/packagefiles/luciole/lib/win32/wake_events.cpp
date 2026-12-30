// Cross-thread wakeups of the main loop: DeferredCall and eventfd() on Win32 events.

#include "core/deferred_call.h"
#include "sys/eventfd.h"
#include "win32/windows_headers.h"

#include <cerrno>
#include <mutex>
#include <utility>

namespace {
  HANDLE handleOf(int fd) { return reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(fd)); }

  std::mutex& deferredMutex() {
    static std::mutex mutex;
    return mutex;
  }
} // namespace

int eventfd(unsigned int initial, int /*flags*/) {
  HANDLE event = CreateEventW(nullptr, TRUE, initial != 0 ? TRUE : FALSE, nullptr);
  return event != nullptr ? static_cast<int>(reinterpret_cast<std::intptr_t>(event)) : -1;
}

void closeEventFd(int fd) { CloseHandle(handleOf(fd)); }

ssize_t read(int fd, std::uint64_t* value, std::size_t /*size*/) {
  if (WaitForSingleObject(handleOf(fd), 0) != WAIT_OBJECT_0) {
    errno = EAGAIN;
    return -1;
  }
  ResetEvent(handleOf(fd));
  *value = 1;
  return sizeof(*value);
}

ssize_t write(int fd, const std::uint64_t* /*value*/, std::size_t /*size*/) {
  if (SetEvent(handleOf(fd)) == FALSE) {
    errno = EBADF;
    return -1;
  }
  return sizeof(std::uint64_t);
}

std::vector<std::function<void()>>& DeferredCall::queue() {
  static std::vector<std::function<void()>> calls;
  return calls;
}

void DeferredCall::callLater(std::function<void()> fn) {
  {
    const std::scoped_lock lock(deferredMutex());
    queue().push_back(std::move(fn));
  }
  SetEvent(handleOf(wakeFd()));
}

std::vector<std::function<void()>> DeferredCall::takePending() {
  const std::scoped_lock lock(deferredMutex());
  return std::exchange(queue(), {});
}

void DeferredCall::drainWakeFd() { ResetEvent(handleOf(wakeFd())); }

int DeferredCall::wakeFd() {
  static const int fd = eventfd(0, 0);
  return fd;
}
