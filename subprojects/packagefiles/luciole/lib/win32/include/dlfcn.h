#pragma once

// ANGLE is linked directly, so there is no loader error to report.
inline const char* dlerror() noexcept { return nullptr; }
