#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_events.h>

class UiSystem;

enum class ConsoleLineType
{
    Info,
    Warning,
    Error,
    Command,
    Log,
    GameLog
};

using ConsoleArgs = std::vector<std::string>;
using ConsoleCommand = std::function<void(const ConsoleArgs& args)>;

struct ConsoleVariable
{
    std::function<std::string()> get;
    std::function<bool(const std::string& value)> set;
};

// Registration replaces an existing entry of the same name. Names are case-insensitive.
void ConsoleRegisterCommand(const std::string& name, const std::string& help, ConsoleCommand command);
void ConsoleRegisterVariable(const std::string& name, const std::string& help, ConsoleVariable variable);
void ConsoleRegisterVariable(const std::string& name, const std::string& help, bool* value, std::function<void()> onChanged = {});
void ConsoleRegisterVariable(const std::string& name, const std::string& help, int* value, std::function<void()> onChanged = {});
void ConsoleRegisterVariable(const std::string& name, const std::string& help, float* value, std::function<void()> onChanged = {});
void ConsoleRegisterVariable(const std::string& name, const std::string& help, std::string* value, std::function<void()> onChanged = {});
void ConsoleUnregister(const std::string& name);
void ConsoleUnregisterAll();

// Runs one line now; several commands can be separated by ';'.
void ConsoleExecute(std::string_view line);
void ConsolePrint(std::string_view text, ConsoleLineType type = ConsoleLineType::Info);
void ConsolePrintf(ConsoleLineType type, const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
void ConsoleClear();
// 1/0, true/false, on/off, yes/no; case-insensitive.
bool ConsoleParseBool(const std::string& text, bool& out);

// Sorted names of commands and variables starting with `prefix`.
std::vector<std::string> ConsoleComplete(std::string_view prefix);
std::vector<std::string> ConsoleGetLines();

void ConsoleSetOpen(bool open);
bool ConsoleIsOpen();

// Engine plumbing. The layout is engine/ui/console.rml (+ console.rcss), ids log, input and suggestions.
bool ConsoleProcessEvent(const SDL_Event& event);
void ConsoleUpdate(UiSystem& ui);
void ConsoleShutdown(UiSystem& ui);
