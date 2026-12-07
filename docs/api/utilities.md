---
title: Utilities
description: Logging, on-screen debug messages, command line, file paths, GUIDs, INI files, crash reporter and profiler macros.
sidebar:
  order: 18
---

## Logging

```cpp
#include "logger.h"
```

| Function | |
| --- | --- |
| `void GameLog(const std::string& message)` | |
| `void GameLogf(const char* fmt, ...)` | printf-style |
| `void EngineLog(...)`, `void EngineLogf(...)` | the same, marked as engine messages |
| `std::string GetCurrentLogFilePath()` | |
| `void SetLogListener(LogListener listener, void* user)` | called for every message, from any thread. `nullptr` removes it. |

```cpp
using LogListener = void (*)(const std::string& message, bool fromGame, void* user);
```

## On-screen debug messages

```cpp
#include "on_screen_debug.h"
```

| Function | |
| --- | --- |
| `AddOnScreenDebugMessage(int64_t key, float seconds, DebugMessageType type, std::string_view message)` | |
| `AddOnScreenDebugMessagef(int64_t key, float seconds, DebugMessageType type, const char* format, ...)` | |
| `RemoveOnScreenDebugMessage(int64_t key)` | |
| `ClearOnScreenDebugMessages()` | |

`key` -1 adds a line; another value replaces the line with that key. `seconds` 0 shows it for one frame. `DebugMessageType` is `Info`, `Warning` or `Error`. Safe from any thread. They do nothing in builds without `KES_DEBUG_TOOLS`.

## Command line

```cpp
#include "command_line.h"
```

| Function | |
| --- | --- |
| `bool CommandLineHasFlag(std::string_view name)` | `-name` or `--name` |
| `bool CommandLineGetValue(std::string_view name, std::string& out)` | `-name=value` or `-name value` |
| `bool CommandLineGetInt(std::string_view name, int& out)` | |
| `bool CommandLineGetFloat(std::string_view name, float& out)` | |
| `const std::vector<std::string>& CommandLineGetArguments()` | |

Names are case-insensitive. The command line is stored by `EngineSetCommandLine`.

## File paths

```cpp
#include "file_paths.h"
```

| Function | |
| --- | --- |
| `std::filesystem::path GetUserDataDirectory()` | per-user writable folder: `%APPDATA%\<Company>\<Name>\` on Windows, `~/.local/share/<Company>/<Name>/` on Linux |
| `std::filesystem::path GetExecutableDirectory()` | |
| `std::string ResolveAssetPath(const char* path)` | content-relative path → file path |
| `void SetAssetRootOverride(const char* path)`, `std::string GetAssetRootOverride()` | what `-assetpath` sets |
| `CollectPositionalCommandLineArguments(argc, argv)` | applies `-assetpath`; call first in `main` |

Save games and other player data belong under `GetUserDataDirectory()`, never next to the executable.

## Guid

```cpp
#include "guid.h"
```

128-bit id. Map entities keep the GUID the editor gave them.

| Member | |
| --- | --- |
| `static Guid Generate()` | random (version 4) |
| `static bool Parse(std::string_view text, Guid& out)` | `xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx`, braces optional |
| `std::string ToString() const` | matches the editor's text form |
| `bool IsValid() const` | not all zero |
| `==`, `!=`, `GuidHash` | for maps and sets |

## IniFile

```cpp
#include "ini_file.h"
```

A small INI document. Section and key names are case-insensitive; order is preserved when written back (comments are dropped).

| Function | |
| --- | --- |
| `LoadFromFile(path)`, `LoadFromString(text)`, `SaveToFile(path)`, `ToString()` | |
| `GetString`, `GetInt`, `GetFloat`, `GetBool` | `(section, key, fallback)` |
| `SetString`, `SetInt`, `SetFloat`, `SetBool` | `(section, key, value)` |
| `Has(section, key)`, `Find(section, key)`, `GetKeys(section)` | |
| `RemoveKey(section, key)`, `Clear()` | |
| `Merge(const IniFile& other)` | overlay another document |

## Embedded config

```cpp
#include "embedded_config.h"
```

```cpp
bool ReadConfigFile(const std::filesystem::path& path, std::string& outText, bool* outFromEmbedded = nullptr);
```

Reads a file. For a path in `<exe>/config/` it returns the copy compiled into the executable when the build uses `KES_EMBED_CONFIG`. Use it for your own files in `config/` so they work in both layouts:

```cpp
std::string text;
if (ReadConfigFile(GetExecutableDirectory() / "config" / "Weapons.ini", text))
    weapons.LoadFromString(text);
```

## Crash reporter

```cpp
#include "crash_reporter.h"
```

| Function | |
| --- | --- |
| `bool CrashReporterCrashedLastRun()` | true once after a crash |
| `void CrashReporterSetTag(const char* key, const char* value)` | added to reports |
| `void CrashReporterReportFatal(const std::string& message)` | report a failure that ends the game without crashing |
| `void CrashReporterSetUploadConsent(bool)` | prefer `GameSettings::SetCrashReportUploadEnabled`, which saves it |

All do nothing when the reporter isn't built or isn't running. See [Crash reporting](../guides/crash-reporting.md).

## Profiler

```cpp
#include "profiler.h"
```

| Macro | |
| --- | --- |
| `KES_ZONE(CATEGORY, "name")` | a zone until the end of the scope. One per scope. |
| `KES_ZONE_FN(CATEGORY)` | named after the function |
| `KES_ZONE_TEXTF(CATEGORY, fmt, ...)`, `KES_ZONE_VALUE(CATEGORY, value)` | annotate the current zone |
| `KES_PROFILE_PLOT("name", int64_t)` | |
| `KES_PROFILE_MESSAGE(text, length)`, `KES_PROFILE_MESSAGE_L("literal")` | |
| `KES_PROFILE_THREAD_NAME("name")` | |
| `KES_PROFILE_IS_CONNECTED()` | |
| `KES_PROFILE_FRAME()` | the engine calls it once per tick |

Categories: `CORE`, `INPUT`, `WINDOW`, `RENDER`, `GPU`, `WORLD`, `ENTITIES`, `PHYSICS`, `ASSETS`, `AUDIO`, `IO`, `UI`. Everything compiles to nothing without `KES_PROFILING`. See [Profiling](../guides/profiling.md).
