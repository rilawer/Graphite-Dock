#pragma once
#include <windows.h>
#include "Frames.h"
namespace diagnostics {
void countScan() noexcept;
void setEventMode(bool active) noexcept;
void record(bool ok, Clock::time_point start) noexcept;
void show(HWND owner, std::size_t items, std::size_t cached) noexcept;
}
