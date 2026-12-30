#include "app/main_loop.h"

#include "core/poll_source.h"
#include "wayland/surface.h"
#include "win32/platform.h"

#include <algorithm>
#include <chrono>
#include <glib.h>
#include <unordered_map>
#include <utility>

MainLoop::MainLoop(WaylandConnection& wayland, std::vector<PollSource*> sources, std::function<bool()> running)
    : m_wayland(wayland), m_sources(std::move(sources)), m_running(std::move(running)) {}

void MainLoop::run() {
  using Clock = std::chrono::steady_clock;
  std::unordered_map<PollSource*, Clock::time_point> deadlines;

  // One wait and dispatch of everything but window messages. Those run last and only from the outer loop: Windows
  // may enter a loop of its own while handling one, which calls back here.
  const auto pass = [&](bool modal) {
    Surface::drainPendingFrameWork();
    Surface::drainPendingRenders();
    if (!m_running()) {
      return;
    }

    std::vector<pollfd> fds{
        {.fd = win32::frameEvent(), .events = POLLIN, .revents = 0},
        {.fd = G_WIN32_MSG_HANDLE, .events = POLLIN, .revents = 0},
    };
    std::vector<std::size_t> starts;
    int timeout = modal ? 0 : -1;
    const auto now = Clock::now();
    for (auto* source : m_sources) {
      starts.push_back(source->addPollFds(fds));
      const int requested = source->pollTimeoutMs();
      if (requested >= 0) {
        const auto proposed = now + std::chrono::milliseconds(requested);
        auto [it, inserted] = deadlines.try_emplace(source, proposed);
        if (!inserted) {
          it->second = std::min(it->second, proposed);
        }
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(it->second - now).count();
        const int vote = static_cast<int>(std::max<std::int64_t>(0, remaining));
        timeout = timeout < 0 ? vote : std::min(timeout, vote);
      } else {
        deadlines.erase(source);
      }
    }
    if (Surface::hasPendingFrameWork() || Surface::hasPendingRenders()) {
      timeout = 0;
    }

    std::vector<GPollFD> handles;
    handles.reserve(fds.size());
    for (const auto& fd : fds) {
      handles.push_back({.fd = fd.fd, .events = static_cast<gushort>(fd.events), .revents = 0});
    }
    if (modal) {
      handles[1].fd = -1; // skipped: Windows' own loop takes the messages
    }
    g_poll(handles.data(), static_cast<guint>(handles.size()), timeout);
    for (std::size_t i = 0; i < fds.size(); ++i) {
      fds[i].revents = static_cast<short>(handles[i].revents);
    }

    win32::dispatchFrames();
    const auto dispatchedAt = Clock::now();
    for (std::size_t i = 0; i < m_sources.size(); ++i) {
      if (auto it = deadlines.find(m_sources[i]); it != deadlines.end() && dispatchedAt >= it->second) {
        deadlines.erase(it);
      }
      m_sources[i]->dispatch(fds, starts[i]);
    }
  };

  struct ModalPump {
    explicit ModalPump(std::function<void()> pump) { win32::setModalPump(std::move(pump)); }
    ~ModalPump() { win32::setModalPump({}); }
  } modalPump([&pass] { pass(true); });
  while (m_running()) {
    pass(false);
    win32::dispatchMessages();
  }
}
