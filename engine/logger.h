#pragma once

#include <string>

#include "engine_types.h"

bool LoggerInitialize(String executablePath);
void LoggerShutdown();

void EngineLog(const std::string& message);
void EngineLogf(const char* fmt, ...);

void GameLog(const std::string& message);
void GameLogf(const char* fmt, ...);

std::string GetCurrentLogFilePath();

// Called for every engine and game message (any thread, after it was written).
// Tools use it to mirror the log; nullptr removes it.
using LogListener = void (*)(const std::string& message, bool fromGame, void* user);
void SetLogListener(LogListener listener, void* user);
void AddLogListener(LogListener listener, void* user);
void RemoveLogListener(LogListener listener, void* user);
