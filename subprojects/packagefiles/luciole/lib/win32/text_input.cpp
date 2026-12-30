// Input methods (Chinese, Japanese, Korean, ...) through IMM32, reported as text-input-v3 events.

#include "text-input-unstable-v3-client-protocol.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

struct zwp_text_input_v3 {
  const zwp_text_input_v3_listener* listener = nullptr;
  void* data = nullptr;
  wl_surface* focus = nullptr;
  bool enabled = false;
  std::uint32_t commits = 0;
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t height = 0;
};

namespace {
  zwp_text_input_v3* gInput = nullptr;

  // Puts the candidate list at the text cursor.
  void placeCandidates(const zwp_text_input_v3& input, HIMC context) {
    const double scale = win32::scaleOf(input.focus);
    const auto pixels = [scale](std::int32_t value) { return static_cast<LONG>(std::lround(value * scale)); };
    COMPOSITIONFORM composition{};
    composition.dwStyle = CFS_POINT;
    composition.ptCurrentPos = {pixels(input.x), pixels(input.y)};
    ImmSetCompositionWindow(context, &composition);
    CANDIDATEFORM candidates{};
    candidates.dwStyle = CFS_EXCLUDE;
    candidates.ptCurrentPos = {pixels(input.x), pixels(input.y + input.height)};
    candidates.rcArea = {pixels(input.x), pixels(input.y), pixels(input.x) + 1, pixels(input.y + input.height)};
    ImmSetCandidateWindow(context, &candidates);
  }

  std::wstring compositionString(HIMC context, DWORD kind) {
    const LONG bytes = ImmGetCompositionStringW(context, kind, nullptr, 0);
    std::wstring text(static_cast<std::size_t>(std::max(0L, bytes)) / sizeof(wchar_t), L'\0');
    if (!text.empty()) {
      ImmGetCompositionStringW(context, kind, text.data(), static_cast<DWORD>(bytes));
    }
    return text;
  }

  void applyContext(const zwp_text_input_v3& input) {
    if (input.focus == nullptr) {
      return;
    }
    HWND window = win32::windowHandle(input.focus);
    // Without a text field, keys go to shortcuts instead of the input method.
    ImmAssociateContextEx(window, nullptr, input.enabled ? IACE_DEFAULT : 0);
    if (HIMC context = input.enabled ? ImmGetContext(window) : nullptr) {
      placeCandidates(input, context);
      ImmReleaseContext(window, context);
    }
  }
} // namespace

zwp_text_input_v3* zwp_text_input_manager_v3_get_text_input(zwp_text_input_manager_v3* /*manager*/, wl_seat* /*seat*/) {
  gInput = new zwp_text_input_v3;
  return gInput;
}

int zwp_text_input_v3_add_listener(zwp_text_input_v3* input, const zwp_text_input_v3_listener* listener, void* data) {
  input->listener = listener;
  input->data = data;
  return 0;
}

void zwp_text_input_v3_destroy(zwp_text_input_v3* input) {
  if (gInput == input) {
    gInput = nullptr;
  }
  delete input;
}

void zwp_text_input_v3_enable(zwp_text_input_v3* input) { input->enabled = true; }
void zwp_text_input_v3_disable(zwp_text_input_v3* input) { input->enabled = false; }

void zwp_text_input_v3_set_cursor_rectangle(
    zwp_text_input_v3* input, std::int32_t x, std::int32_t y, std::int32_t /*width*/, std::int32_t height
) {
  input->x = x;
  input->y = y;
  input->height = height;
}

void zwp_text_input_v3_commit(zwp_text_input_v3* input) {
  ++input->commits;
  applyContext(*input);
}

void win32::textInputFocus(wl_surface* surface, bool entered) {
  if (gInput == nullptr || gInput->listener == nullptr) {
    return;
  }
  gInput->enabled = false; // text-input-v3 resets its state with the focus
  if (entered) {
    gInput->focus = surface;
    applyContext(*gInput);
    gInput->listener->enter(gInput->data, gInput, surface);
  } else {
    gInput->listener->leave(gInput->data, gInput, surface);
    if (gInput != nullptr) {
      gInput->focus = nullptr;
    }
  }
}

bool win32::imeMessage(wl_surface* surface, unsigned message, std::intptr_t lParam) {
  if (gInput == nullptr || gInput->listener == nullptr || gInput->focus != surface) {
    return false;
  }
  const auto& listener = *gInput->listener;
  if (message == WM_IME_STARTCOMPOSITION) {
    applyContext(*gInput);
    return true;
  }
  if (message == WM_IME_COMPOSITION) {
    HIMC context = ImmGetContext(windowHandle(surface));
    if (context == nullptr) {
      return false;
    }
    const bool result = (lParam & GCS_RESULTSTR) != 0;
    const auto committed = result ? utf8(compositionString(context, GCS_RESULTSTR)) : std::string{};
    const auto composing = (lParam & GCS_COMPSTR) != 0 ? compositionString(context, GCS_COMPSTR) : std::wstring{};
    const auto cursor =
        static_cast<std::size_t>(std::max(0L, ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0) & 0xFFFF));
    ImmReleaseContext(windowHandle(surface), context);
    if (result) {
      listener.commit_string(gInput->data, gInput, committed.c_str());
    }
    const auto preedit = utf8(composing);
    const auto offset = static_cast<std::int32_t>(
        utf8(std::wstring_view(composing).substr(0, std::min(cursor, composing.size()))).size()
    );
    listener.preedit_string(gInput->data, gInput, preedit.c_str(), offset, offset);
  } else {
    listener.preedit_string(gInput->data, gInput, "", 0, 0);
  }
  listener.done(gInput->data, gInput, gInput->commits);
  return true;
}
