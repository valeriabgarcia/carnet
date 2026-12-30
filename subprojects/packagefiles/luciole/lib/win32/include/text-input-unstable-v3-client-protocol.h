#pragma once

// text-input-v3 on top of the Windows input method API (IMM32); see win32/text_input.cpp.

#include "wayland-client-protocol.h"

struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;

enum zwp_text_input_v3_content_hint {
  ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE = 0x0,
  ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT = 0x40,
  ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA = 0x80,
  ZWP_TEXT_INPUT_V3_CONTENT_HINT_PREEDIT_SHOWN = 0x800,
};
enum zwp_text_input_v3_content_purpose {
  ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL = 0,
  ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD = 8,
};
enum zwp_text_input_v3_change_cause {
  ZWP_TEXT_INPUT_V3_CHANGE_CAUSE_INPUT_METHOD = 0,
  ZWP_TEXT_INPUT_V3_CHANGE_CAUSE_OTHER = 1,
};
enum zwp_text_input_v3_action { ZWP_TEXT_INPUT_V3_ACTION_NONE = 0, ZWP_TEXT_INPUT_V3_ACTION_SUBMIT = 1 };

struct zwp_text_input_v3_listener {
  void (*enter)(void*, zwp_text_input_v3*, wl_surface*);
  void (*leave)(void*, zwp_text_input_v3*, wl_surface*);
  void (*preedit_string)(void*, zwp_text_input_v3*, const char*, std::int32_t, std::int32_t);
  void (*commit_string)(void*, zwp_text_input_v3*, const char*);
  void (*delete_surrounding_text)(void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t);
  void (*done)(void*, zwp_text_input_v3*, std::uint32_t);
  void (*action)(void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t);
  void (*language)(void*, zwp_text_input_v3*, const char*);
  void (*preedit_hint)(void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t, std::uint32_t);
};

zwp_text_input_v3* zwp_text_input_manager_v3_get_text_input(zwp_text_input_manager_v3* manager, wl_seat* seat);
int zwp_text_input_v3_add_listener(zwp_text_input_v3* input, const zwp_text_input_v3_listener* listener, void* data);
inline std::uint32_t zwp_text_input_v3_get_version(zwp_text_input_v3*) { return 1; }
void zwp_text_input_v3_destroy(zwp_text_input_v3* input);
void zwp_text_input_v3_enable(zwp_text_input_v3* input);
void zwp_text_input_v3_disable(zwp_text_input_v3* input);
void zwp_text_input_v3_set_cursor_rectangle(
    zwp_text_input_v3* input, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height
);
void zwp_text_input_v3_commit(zwp_text_input_v3* input);
inline void zwp_text_input_v3_set_surrounding_text(zwp_text_input_v3*, const char*, std::int32_t, std::int32_t) {}
inline void zwp_text_input_v3_set_content_type(zwp_text_input_v3*, std::uint32_t, std::uint32_t) {}
inline void zwp_text_input_v3_set_text_change_cause(zwp_text_input_v3*, std::uint32_t) {}
