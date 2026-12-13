#include "console.h"
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include "engine_configuration.h"
#include "logger.h"
#include "ui_system.h"

namespace
{
    constexpr const char* kDocumentPath = "engine/ui/console.rml";
    constexpr size_t kMaxLines = 2000;
    constexpr size_t kMaxHistory = 100;
    constexpr size_t kMaxSuggestions = 10;

    struct Entry
    {
        std::string name;
        std::string help;
        ConsoleCommand command;
        ConsoleVariable variable;
        bool IsVariable() const { return static_cast<bool>(variable.get); }
    };

    struct Line
    {
        uint64_t id = 0;
        ConsoleLineType type = ConsoleLineType::Info;
        std::string time;
        std::string text;
    };

    class InputListener final : public Rml::EventListener
    {
    public:
        void ProcessEvent(Rml::Event& event) override;
    };

    struct State
    {
        std::mutex linesMutex;
        std::deque<Line> lines;
        uint64_t nextLineId = 1;
        bool cleared = false;

        std::map<std::string, Entry> entries;
        std::vector<std::string> history;
        size_t historyPos = 0;
        std::vector<std::string> queued;

        bool ready = false;
        bool open = false;
        bool swallowText = false;
        bool loadFailed = false;
        bool suggestionsDirty = true;
        Rml::ElementDocument* document = nullptr;
        Rml::Element* log = nullptr;
        Rml::ElementFormControlInput* input = nullptr;
        Rml::Element* suggestions = nullptr;
        uint64_t shownLineId = 0;
        InputListener listener;
    };

    State& GetState()
    {
        static State state;
        return state;
    }

    std::string Lower(std::string_view text)
    {
        std::string out(text);
        for (char& c : out)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    }

    std::string EscapeRml(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (char c : text)
        {
            switch (c)
            {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default:  out += c; break;
            }
        }
        return out;
    }

    std::string Now()
    {
        const std::time_t now = std::time(nullptr);
        std::tm local = {};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char buffer[16];
        std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
        return buffer;
    }

    // "[UI] text" -> a dimmed tag and the text.
    std::string LineRml(const Line& line)
    {
        std::string_view text = line.text;
        std::string rml = "<span class=\"time\">" + line.time + "</span>";
        if (text.size() > 2 && text[0] == '[')
        {
            const size_t close = text.find(']');
            if (close != std::string_view::npos && close < 24)
            {
                rml += "<span class=\"tag\">" + EscapeRml(text.substr(0, close + 1)) + "</span>";
                text.remove_prefix(close + 1);
                while (!text.empty() && text.front() == ' ')
                    text.remove_prefix(1);
            }
        }
        return rml + "<span class=\"text\">" + EscapeRml(text) + "</span>";
    }

    const char* LineClass(ConsoleLineType type)
    {
        switch (type)
        {
        case ConsoleLineType::Warning: return "line warning";
        case ConsoleLineType::Error:   return "line error";
        case ConsoleLineType::Command: return "line command";
        case ConsoleLineType::Log:     return "line log";
        case ConsoleLineType::GameLog: return "line gamelog";
        default:                       return "line info";
        }
    }

    // Quotes group words; ';' outside quotes ends a command.
    std::vector<ConsoleArgs> Tokenize(std::string_view line)
    {
        std::vector<ConsoleArgs> commands(1);
        std::string token;
        bool inQuotes = false, haveToken = false;
        auto flush = [&]
        {
            if (haveToken)
                commands.back().push_back(token);
            token.clear();
            haveToken = false;
        };
        for (char c : line)
        {
            if (c == '"')
            {
                inQuotes = !inQuotes;
                haveToken = true;
            }
            else if (!inQuotes && c == ';')
            {
                flush();
                commands.emplace_back();
            }
            else if (!inQuotes && std::isspace(static_cast<unsigned char>(c)))
                flush();
            else
            {
                token += c;
                haveToken = true;
            }
        }
        flush();
        std::erase_if(commands, [](const ConsoleArgs& args) { return args.empty(); });
        return commands;
    }

    bool ParseBool(const std::string& text, bool& out)
    {
        const std::string v = Lower(text);
        if (v == "1" || v == "true" || v == "on" || v == "yes")
            out = true;
        else if (v == "0" || v == "false" || v == "off" || v == "no")
            out = false;
        else
            return false;
        return true;
    }

    std::string Join(const ConsoleArgs& args, size_t first)
    {
        std::string out;
        for (size_t i = first; i < args.size(); ++i)
        {
            if (i > first)
                out += ' ';
            out += args[i];
        }
        return out;
    }

    std::string Describe(const Entry& entry)
    {
        std::string text = entry.name;
        if (entry.IsVariable())
            text += " = " + entry.variable.get();
        if (!entry.help.empty())
            text += "  - " + entry.help;
        return text;
    }

    void RunCommand(const ConsoleArgs& args)
    {
        State& state = GetState();
        const auto it = state.entries.find(Lower(args[0]));
        if (it == state.entries.end())
        {
            ConsolePrintf(ConsoleLineType::Error, "Unknown command: %s", args[0].c_str());
            return;
        }
        const Entry entry = it->second; // the command may unregister itself
        if (!entry.IsVariable())
        {
            entry.command(ConsoleArgs(args.begin() + 1, args.end()));
            return;
        }
        if (args.size() == 1)
        {
            ConsolePrint(Describe(entry));
            return;
        }
        const std::string value = Join(args, 1);
        if (!entry.variable.set || !entry.variable.set(value))
            ConsolePrintf(ConsoleLineType::Error, "Invalid value for %s: %s", entry.name.c_str(), value.c_str());
    }

    void RegisterBuiltIns()
    {
        ConsoleRegisterCommand("help", "List commands and variables, or describe one", [](const ConsoleArgs& args)
        {
            State& state = GetState();
            if (!args.empty())
            {
                const auto it = state.entries.find(Lower(args[0]));
                ConsolePrint(it != state.entries.end() ? Describe(it->second) : "Unknown command: " + args[0],
                    it != state.entries.end() ? ConsoleLineType::Info : ConsoleLineType::Error);
                return;
            }
            for (const auto& [key, entry] : state.entries)
                ConsolePrint(Describe(entry));
        });
        ConsoleRegisterCommand("find", "List commands and variables whose name or help contains the text", [](const ConsoleArgs& args)
        {
            const std::string needle = Lower(Join(args, 0));
            for (const auto& [key, entry] : GetState().entries)
            {
                if (key.find(needle) != std::string::npos || Lower(entry.help).find(needle) != std::string::npos)
                    ConsolePrint(Describe(entry));
            }
        });
        ConsoleRegisterCommand("toggle", "Flip a 0/1 variable", [](const ConsoleArgs& args)
        {
            if (args.empty())
                return ConsolePrint("toggle <variable>", ConsoleLineType::Error);
            State& state = GetState();
            const auto it = state.entries.find(Lower(args[0]));
            bool value = false;
            if (it == state.entries.end() || !it->second.IsVariable() || !ParseBool(it->second.variable.get(), value))
                return ConsolePrintf(ConsoleLineType::Error, "Not a 0/1 variable: %s", args[0].c_str());
            const Entry entry = it->second;
            if (!entry.variable.set || !entry.variable.set(value ? "0" : "1"))
                return ConsolePrintf(ConsoleLineType::Error, "%s can't be changed", entry.name.c_str());
            ConsolePrint(Describe(entry));
        });
        ConsoleRegisterCommand("echo", "Print the text", [](const ConsoleArgs& args) { ConsolePrint(Join(args, 0)); });
        ConsoleRegisterCommand("clear", "Clear the console", [](const ConsoleArgs&) { ConsoleClear(); });
    }

    void LogToConsole(const std::string& message, bool fromGame, void*)
    {
        ConsolePrint(message, fromGame ? ConsoleLineType::GameLog : ConsoleLineType::Log);
    }

    struct LogCapture
    {
        LogCapture() { AddLogListener(&LogToConsole, nullptr); }
        ~LogCapture() { RemoveLogListener(&LogToConsole, nullptr); }
    };

    State& Ready()
    {
        State& state = GetState();
        if (!state.ready)
        {
            state.ready = true;
#if ENGINE_ALLOW_DEBUG_MODE
            static LogCapture capture;
#endif
            RegisterBuiltIns();
        }
        return state;
    }

    void SetInputText(const std::string& text)
    {
        State& state = GetState();
        if (!state.input)
            return;
        state.input->SetValue(text);
        const int end = static_cast<int>(text.size());
        state.input->SetSelectionRange(end, end);
        state.suggestionsDirty = true;
    }

    void Complete()
    {
        State& state = GetState();
        if (!state.input)
            return;
        const std::string text = state.input->GetValue();
        if (text.find(' ') != std::string::npos)
            return;
        const std::vector<std::string> matches = ConsoleComplete(text);
        if (matches.empty())
            return;
        if (matches.size() == 1)
            return SetInputText(matches[0] + " ");
        std::string common = matches[0];
        for (const std::string& match : matches)
        {
            size_t n = 0;
            while (n < common.size() && n < match.size() && std::tolower((unsigned char)common[n]) == std::tolower((unsigned char)match[n]))
                ++n;
            common.resize(n);
        }
        if (common.size() > text.size())
            SetInputText(common);
    }

    void StepHistory(int direction)
    {
        State& state = GetState();
        if (state.history.empty())
            return;
        if (direction < 0 && state.historyPos > 0)
            --state.historyPos;
        else if (direction > 0 && state.historyPos < state.history.size())
            ++state.historyPos;
        SetInputText(state.historyPos < state.history.size() ? state.history[state.historyPos] : std::string());
    }

    void InputListener::ProcessEvent(Rml::Event& event)
    {
        State& state = GetState();
        if (event.GetId() == Rml::EventId::Click)
        {
            for (Rml::Element* element = event.GetTargetElement(); element; element = element->GetParentNode())
            {
                if (const Rml::Variant* name = element->GetAttribute("data-name"))
                {
                    SetInputText(name->Get<Rml::String>() + " ");
                    if (state.input)
                        state.input->Focus();
                    return;
                }
            }
            return;
        }
        if (event.GetId() == Rml::EventId::Change)
        {
            state.suggestionsDirty = true;
            return;
        }
        if (event.GetId() != Rml::EventId::Keydown || !state.input)
            return;

        switch (event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN))
        {
        case Rml::Input::KI_RETURN:
        case Rml::Input::KI_NUMPADENTER:
        {
            const std::string line = state.input->GetValue();
            if (!line.empty())
            {
                state.queued.push_back(line);
                if (state.history.empty() || state.history.back() != line)
                    state.history.push_back(line);
                if (state.history.size() > kMaxHistory)
                    state.history.erase(state.history.begin());
            }
            state.historyPos = state.history.size();
            SetInputText({});
            break;
        }
        case Rml::Input::KI_UP: StepHistory(-1); break;
        case Rml::Input::KI_DOWN: StepHistory(1); break;
        case Rml::Input::KI_TAB: Complete(); break;
        case Rml::Input::KI_ESCAPE: ConsoleSetOpen(false); break;
        default: return;
        }
        event.StopPropagation();
    }

    void BindDocument(Rml::ElementDocument* document)
    {
        State& state = GetState();
        state.document = document;
        state.log = document ? document->GetElementById("log") : nullptr;
        state.input = document ? rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("input")) : nullptr;
        state.suggestions = document ? document->GetElementById("suggestions") : nullptr;
        state.shownLineId = 0;
        state.suggestionsDirty = true;
        if (document && (!state.log || !state.input))
            EngineLogf("[Console] %s needs elements with ids \"log\" and \"input\".", kDocumentPath);
        if (state.input)
        {
            state.input->AddEventListener(Rml::EventId::Keydown, &state.listener);
            state.input->AddEventListener(Rml::EventId::Change, &state.listener);
        }
        if (state.suggestions)
            state.suggestions->AddEventListener(Rml::EventId::Click, &state.listener);
    }

    void AppendLines()
    {
        State& state = GetState();
        if (!state.log)
            return;
        std::vector<Line> fresh;
        bool cleared = false;
        {
            std::lock_guard<std::mutex> lock(state.linesMutex);
            cleared = state.cleared;
            state.cleared = false;
            for (const Line& line : state.lines)
            {
                if (line.id > state.shownLineId)
                    fresh.push_back(line);
            }
        }
        if (cleared)
            state.log->SetInnerRML("");
        if (fresh.empty())
            return;

        const bool firstFill = state.shownLineId == 0;
        const bool atBottom = state.log->GetScrollTop() + state.log->GetClientHeight() >= state.log->GetScrollHeight() - 4.0f;
        for (const Line& line : fresh)
        {
            Rml::ElementPtr element = state.document->CreateElement("div");
            element->SetClassNames(LineClass(line.type));
            element->SetInnerRML(LineRml(line));
            state.log->AppendChild(std::move(element));
        }
        state.shownLineId = fresh.back().id;
        while (state.log->GetNumChildren() > static_cast<int>(kMaxLines))
            state.log->RemoveChild(state.log->GetFirstChild());
        if (atBottom || firstFill)
        {
            state.document->UpdateDocument();
            state.log->SetScrollTop(state.log->GetScrollHeight() - state.log->GetClientHeight());
        }
    }

    void UpdateSuggestions()
    {
        State& state = GetState();
        if (!state.suggestions || !state.input || !state.suggestionsDirty)
            return;
        state.suggestionsDirty = false;
        const std::string text = state.input->GetValue();
        std::string rml;
        if (!text.empty() && text.find(' ') == std::string::npos)
        {
            std::vector<std::string> matches = ConsoleComplete(text);
            if (matches.size() > kMaxSuggestions)
                matches.resize(kMaxSuggestions);
            for (const std::string& name : matches)
            {
                const Entry& entry = state.entries.at(Lower(name));
                const std::string detail = entry.IsVariable() ? entry.variable.get() : entry.help;
                rml += "<div class=\"suggestion\" data-name=\"" + EscapeRml(entry.name) + "\"><span class=\"name\">" +
                    EscapeRml(entry.name) + "</span><span class=\"detail\">" + EscapeRml(detail) + "</span></div>";
            }
        }
        state.suggestions->SetInnerRML(rml);
        state.suggestions->SetClass("empty", rml.empty());
    }
}

void ConsoleRegisterCommand(const std::string& name, const std::string& help, ConsoleCommand command)
{
    State& state = Ready();
    if (name.empty() || !command)
        return;
    state.entries[Lower(name)] = Entry{ name, help, std::move(command), {} };
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, ConsoleVariable variable)
{
    State& state = Ready();
    if (name.empty() || !variable.get)
        return;
    state.entries[Lower(name)] = Entry{ name, help, {}, std::move(variable) };
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, bool* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{
        [value] { return std::string(*value ? "1" : "0"); },
        [value, onChanged](const std::string& text)
        {
            if (!ParseBool(text, *value))
                return false;
            if (onChanged)
                onChanged();
            return true;
        } });
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, int* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{
        [value] { return std::to_string(*value); },
        [value, onChanged](const std::string& text)
        {
            char* end = nullptr;
            const long parsed = std::strtol(text.c_str(), &end, 10);
            if (end == text.c_str() || *end)
                return false;
            *value = static_cast<int>(parsed);
            if (onChanged)
                onChanged();
            return true;
        } });
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, float* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{
        [value]
        {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%g", *value);
            return std::string(buffer);
        },
        [value, onChanged](const std::string& text)
        {
            char* end = nullptr;
            const float parsed = std::strtof(text.c_str(), &end);
            if (end == text.c_str() || *end)
                return false;
            *value = parsed;
            if (onChanged)
                onChanged();
            return true;
        } });
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, std::string* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{
        [value] { return *value; },
        [value, onChanged](const std::string& text)
        {
            *value = text;
            if (onChanged)
                onChanged();
            return true;
        } });
}

void ConsoleUnregister(const std::string& name)
{
    GetState().entries.erase(Lower(name));
}

void ConsoleUnregisterAll()
{
    GetState().entries.clear();
    RegisterBuiltIns();
}

void ConsoleExecute(std::string_view line)
{
    Ready();
    ConsolePrint(std::string("> ") + std::string(line), ConsoleLineType::Command);
    for (const ConsoleArgs& args : Tokenize(line))
        RunCommand(args);
}

void ConsolePrint(std::string_view text, ConsoleLineType type)
{
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.linesMutex);
    state.lines.push_back(Line{ state.nextLineId++, type, Now(), std::string(text) });
    if (state.lines.size() > kMaxLines)
        state.lines.pop_front();
}

void ConsolePrintf(ConsoleLineType type, const char* format, ...)
{
    char buffer[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format ? format : "", args);
    va_end(args);
    ConsolePrint(buffer, type);
}

void ConsoleClear()
{
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.linesMutex);
    state.lines.clear();
    state.cleared = true;
}

std::vector<std::string> ConsoleComplete(std::string_view prefix)
{
    const std::string key = Lower(prefix);
    std::vector<std::string> names;
    for (const auto& [name, entry] : Ready().entries)
    {
        if (name.compare(0, key.size(), key) == 0)
            names.push_back(entry.name);
    }
    return names;
}

std::vector<std::string> ConsoleGetLines()
{
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.linesMutex);
    std::vector<std::string> out;
    out.reserve(state.lines.size());
    for (const Line& line : state.lines)
        out.push_back(line.text);
    return out;
}

void ConsoleSetOpen(bool open)
{
    GetState().open = open;
}

bool ConsoleIsOpen()
{
    return GetState().open;
}

bool ConsoleProcessEvent(const SDL_Event& event)
{
#if ENGINE_ALLOW_DEBUG_MODE
    State& state = GetState();
    if (event.type == SDL_EVENT_KEY_DOWN)
    {
        if (event.key.scancode == SDL_SCANCODE_GRAVE)
        {
            if (!event.key.repeat)
                state.open = !state.open;
            state.swallowText = true;
            return true;
        }
        state.swallowText = false;
    }
    else if (event.type == SDL_EVENT_TEXT_INPUT && state.swallowText)
    {
        state.swallowText = false;
        return true;
    }
#else
    (void)event;
#endif
    return false;
}

void ConsoleUpdate(UiSystem& ui)
{
    State& state = Ready();
    std::vector<std::string> queued = std::move(state.queued);
    state.queued.clear();
    for (const std::string& line : queued)
        ConsoleExecute(line);

    if (!ui.IsInitialized())
        return;
    Rml::ElementDocument* current = ui.GetDocument(kDocumentPath);
    if (current != state.document)
        BindDocument(current);
    if (!state.document)
    {
        if (!state.open || state.loadFailed)
            return;
        Rml::ElementDocument* document = ui.LoadDocument(kDocumentPath, false);
        state.loadFailed = !document;
        if (!document)
        {
            state.open = false;
            return;
        }
        BindDocument(document);
    }

    if (state.open)
    {
        if (!state.document->IsVisible())
        {
            state.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
            state.historyPos = state.history.size();
            state.suggestionsDirty = true;
        }
        state.document->PullToFront();
        if (state.input && ui.GetContext()->GetFocusElement() != state.input)
            state.input->Focus();
        AppendLines();
        UpdateSuggestions();
    }
    else if (state.document->IsVisible())
    {
        if (state.input)
            state.input->Blur();
        state.document->Hide();
    }
}

void ConsoleShutdown(UiSystem& ui)
{
    State& state = GetState();
    if (ui.IsInitialized())
    {
        if (Rml::ElementDocument* document = ui.GetDocument(kDocumentPath))
            ui.CloseDocument(document);
    }
    BindDocument(nullptr);
    state.open = false;
    state.loadFailed = false;
    state.queued.clear();
}
