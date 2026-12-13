#pragma once
#include <cstdint>
#include <string_view>

class UiSystem;

enum class DebugMessageType
{
    Info,
    Warning,
    Error
};

// key -1 adds a line, other keys replace their line. Any thread; does nothing without ENGINE_ALLOW_DEBUG_MODE.
void AddOnScreenDebugMessage(int64_t key, float seconds, DebugMessageType type, std::string_view message);
void AddOnScreenDebugMessagef(int64_t key, float seconds, DebugMessageType type, const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;
void RemoveOnScreenDebugMessage(int64_t key);
void ClearOnScreenDebugMessages();

void OnScreenDebugUpdate(UiSystem& ui, float dt);
void OnScreenDebugShutdown(UiSystem& ui);
