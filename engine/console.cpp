#include "console.h"
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <cctype>
#include <cmath>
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
    constexpr int kWheelLines = 3;
    constexpr int kMaxRows = 256;
    constexpr double kNewLinesInterval = 1.0 / 30.0;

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
        uint64_t linesVersion = 1;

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
        Rml::Element* logLines = nullptr;
        Rml::Element* scrollbar = nullptr;
        Rml::Element* thumb = nullptr;
        Rml::ElementFormControlInput* input = nullptr;
        Rml::Element* suggestions = nullptr;
        InputListener listener;

        // Only the lines around the view are in the DOM: RmlUi lays out and walks every element of a document each frame.
        // The view's bottom edge sits anchorOffset px above the bottom of line anchorLineId; 0 follows the newest.
        uint64_t anchorLineId = 0;
        float anchorOffset = 0.0f;
        float pendingScroll = 0.0f; // px, positive toward older lines
        float rowHeight = 0.0f;
        float pageHeight = 0.0f;
        int rows = 0; // lines rendered on each side of the anchor
        uint64_t shownVersion = 0;
        uint64_t shownAnchor = ~0ull;
        float shownOffset = -1.0f;
        int shownRows = 0;
        uint64_t shownFirstId = 0; // ids shownFirstId..shownFirstId+children-1 are in log-lines
        float linesBottom = 0.0f;
        int viewFirst = 0, viewShown = 0, viewTotal = 0;
        float thumbTop = -1.0f, thumbHeight = -1.0f;
        Uint64 lastRefresh = 0;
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
        std::erase_if(commands, [](const ConsoleArgs& args)
            { return args.empty(); });
        return commands;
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
                ConsolePrint(Describe(entry)); });
        ConsoleRegisterCommand("find", "List commands and variables whose name or help contains the text", [](const ConsoleArgs& args)
            {
            const std::string needle = Lower(Join(args, 0));
            for (const auto& [key, entry] : GetState().entries)
            {
                if (key.find(needle) != std::string::npos || Lower(entry.help).find(needle) != std::string::npos)
                    ConsolePrint(Describe(entry));
            } });
        ConsoleRegisterCommand("toggle", "Flip a 0/1 variable", [](const ConsoleArgs& args)
            {
            if (args.empty())
                return ConsolePrint("toggle <variable>", ConsoleLineType::Error);
            State& state = GetState();
            const auto it = state.entries.find(Lower(args[0]));
            bool value = false;
            if (it == state.entries.end() || !it->second.IsVariable() || !ConsoleParseBool(it->second.variable.get(), value))
                return ConsolePrintf(ConsoleLineType::Error, "Not a 0/1 variable: %s", args[0].c_str());
            const Entry entry = it->second;
            if (!entry.variable.set || !entry.variable.set(value ? "0" : "1"))
                return ConsolePrintf(ConsoleLineType::Error, "%s can't be changed", entry.name.c_str());
            ConsolePrint(Describe(entry)); });
        ConsoleRegisterCommand("echo", "Print the text", [](const ConsoleArgs& args)
            { ConsolePrint(Join(args, 0)); });
        ConsoleRegisterCommand("clear", "Clear the console", [](const ConsoleArgs&)
            { ConsoleClear(); });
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

    float LogRowHeight()
    {
        const State& state = GetState();
        return state.rowHeight > 0.0f ? state.rowHeight : 16.0f;
    }

    void InputListener::ProcessEvent(Rml::Event& event)
    {
        State& state = GetState();
        if (event.GetId() == Rml::EventId::Mousescroll)
        {
            state.pendingScroll -= event.GetParameter<float>("wheel_delta_y", 0.0f) * kWheelLines * LogRowHeight();
            event.StopPropagation();
            return;
        }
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
            state.anchorLineId = 0;
            state.anchorOffset = 0.0f;
            state.pendingScroll = 0.0f;
            state.lastRefresh = 0;
            SetInputText({});
            break;
        }
        case Rml::Input::KI_PRIOR:  state.pendingScroll += state.pageHeight; break;
        case Rml::Input::KI_NEXT:   state.pendingScroll -= state.pageHeight; break;
        case Rml::Input::KI_UP:     StepHistory(-1); break;
        case Rml::Input::KI_DOWN:   StepHistory(1); break;
        case Rml::Input::KI_TAB:    Complete(); break;
        case Rml::Input::KI_ESCAPE: ConsoleSetOpen(false); break;
        default:                    return;
        }
        event.StopPropagation();
    }

    void BindDocument(Rml::ElementDocument* document)
    {
        State& state = GetState();
        state.document = document;
        state.log = document ? document->GetElementById("log") : nullptr;
        state.logLines = document ? document->GetElementById("log-lines") : nullptr;
        state.scrollbar = document ? document->GetElementById("log-scrollbar") : nullptr;
        state.thumb = document ? document->GetElementById("log-thumb") : nullptr;
        state.rowHeight = 0.0f;
        state.shownVersion = 0;
        state.shownFirstId = 0;
        state.linesBottom = 0.0f;
        state.thumbHeight = -1.0f;
        state.input = document ? rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("input")) : nullptr;
        state.suggestions = document ? document->GetElementById("suggestions") : nullptr;
        state.suggestionsDirty = true;
        if (document && (!state.log || !state.logLines || !state.input))
            EngineLogf("[Console] %s needs elements with ids \"log\", \"log-lines\" and \"input\".", kDocumentPath);
        if (state.log)
            state.log->AddEventListener(Rml::EventId::Mousescroll, &state.listener);
        if (state.input)
        {
            state.input->AddEventListener(Rml::EventId::Keydown, &state.listener);
            state.input->AddEventListener(Rml::EventId::Change, &state.listener);
        }
        if (state.suggestions)
            state.suggestions->AddEventListener(Rml::EventId::Click, &state.listener);
    }

    void RefreshLog()
    {
        State& state = GetState();
        if (!state.log || !state.logLines)
            return;
        Rml::Element* container = state.logLines;

        for (int i = 0; i < container->GetNumChildren(); ++i)
        {
            const float height = container->GetChild(i)->GetOffsetHeight();
            if (height > 0.0f && (state.rowHeight <= 0.0f || height < state.rowHeight))
                state.rowHeight = height;
        }
        // log-lines' parent clips, so it is the view.
        Rml::Element* viewport = container->GetParentNode() ? container->GetParentNode() : state.log;
        const float viewHeight = viewport->GetClientHeight();
        const float avail = std::max(viewHeight, 1.0f);
        const float estimate = LogRowHeight();
        state.rows = state.rowHeight > 0.0f && viewHeight > 0.0f
            ? std::clamp(static_cast<int>(std::ceil(viewHeight / state.rowHeight)) + 1, 1, kMaxRows)
            : kMaxRows / 4;
        state.pageHeight = std::max(avail - estimate, estimate);

        // Lines not in the DOM yet count as one row until they are laid out.
        auto heightOf = [&](uint64_t id)
        {
            if (id >= state.shownFirstId && id - state.shownFirstId < static_cast<uint64_t>(container->GetNumChildren()))
            {
                const float height = container->GetChild(static_cast<int>(id - state.shownFirstId))->GetOffsetHeight();
                if (height > 0.0f)
                    return height;
            }
            return estimate;
        };

        Rml::ElementDocument* document = state.document;
        auto span = [document](Rml::Element& parent, const char* className, std::string_view text)
        {
            Rml::ElementPtr element = document->CreateElement("span");
            element->SetClassNames(className);
            element->AppendChild(document->CreateTextNode(Rml::String(text)));
            parent.AppendChild(std::move(element));
        };
        // Text nodes, not RML: log text is shown as written and never parsed.
        auto makeLine = [&](const Line& line)
        {
            Rml::ElementPtr element = document->CreateElement("div");
            element->SetClassNames(LineClass(line.type));
            std::string_view text = line.text;
            span(*element, "time", line.time);
            if (text.size() > 2 && text[0] == '[')
            {
                const size_t close = text.find(']');
                if (close != std::string_view::npos && close < 24)
                {
                    span(*element, "tag", text.substr(0, close + 1));
                    text.remove_prefix(close + 1);
                    while (!text.empty() && text.front() == ' ')
                        text.remove_prefix(1);
                }
            }
            span(*element, "text", text);
            return element;
        };

        bool rebuild = false;
        int total = 0;
        uint64_t front = 0, anchor = 0, firstId = 0, lastId = 0;
        float offset = 0.0f;
        std::vector<Line> visible;
        {
            std::lock_guard<std::mutex> lock(state.linesMutex);
            total = static_cast<int>(state.lines.size());
            const float scroll = state.pendingScroll;
            state.pendingScroll = 0.0f;
            if (total > 0)
            {
                front = state.lines.front().id;
                const uint64_t back = state.lines.back().id;
                anchor = state.anchorLineId ? std::clamp(state.anchorLineId, front, back) : back;
                offset = state.anchorLineId && state.anchorLineId >= front ? state.anchorOffset : 0.0f;
                auto scrollNewer = [&](float px)
                {
                    offset -= px;
                    while (offset < 0.0f && anchor < back)
                        offset += heightOf(++anchor);
                    offset = std::max(offset, 0.0f);
                };
                if (scroll > 0.0f)
                {
                    offset += scroll;
                    while (anchor > front && offset >= heightOf(anchor))
                        offset -= heightOf(anchor--);
                }
                else if (scroll < 0.0f)
                    scrollNewer(-scroll);

                // The oldest line's top never comes below the view's top, also after old lines expire.
                if (anchor != back || offset > 0.0f)
                {
                    float above = heightOf(anchor) - offset;
                    for (uint64_t id = anchor; above < avail && id > front;)
                        above += heightOf(--id);
                    if (above < avail)
                        scrollNewer(avail - above);
                }
                if (anchor == back && offset <= 0.0f)
                    offset = 0.0f;
            }
            state.anchorLineId = total > 0 && (anchor != state.lines.back().id || offset > 0.0f) ? anchor : 0;
            state.anchorOffset = state.anchorLineId ? offset : 0.0f;

            const bool sameView = state.anchorLineId == state.shownAnchor && state.anchorOffset == state.shownOffset &&
                state.rows == state.shownRows;
            const Uint64 now = SDL_GetPerformanceCounter();
            rebuild = !sameView || state.linesVersion != state.shownVersion;
            if (rebuild && sameView && state.shownVersion != 0 &&
                static_cast<double>(now - state.lastRefresh) < kNewLinesInterval * static_cast<double>(SDL_GetPerformanceFrequency()))
                rebuild = false;
            if (rebuild)
            {
                state.lastRefresh = now;
                state.shownVersion = state.linesVersion;
                state.shownAnchor = state.anchorLineId;
                state.shownOffset = state.anchorOffset;
                state.shownRows = state.rows;
                if (total > 0)
                {
                    const uint64_t back = state.lines.back().id;
                    firstId = anchor - std::min<uint64_t>(anchor - front, static_cast<uint64_t>(state.rows));
                    lastId = anchor + std::min<uint64_t>(back - anchor, static_cast<uint64_t>(state.rows));
                    visible.assign(state.lines.begin() + static_cast<ptrdiff_t>(firstId - front),
                        state.lines.begin() + static_cast<ptrdiff_t>(lastId - front) + 1);
                }
            }
        }

        // Outside linesMutex: RmlUi can log, and logging prints to the console.
        if (rebuild && total == 0)
        {
            while (container->GetNumChildren() > 0)
                container->RemoveChild(container->GetLastChild());
        }
        else if (rebuild)
        {
            // Keep the lines that stay in range; only new ones are built.
            uint64_t haveFirst = state.shownFirstId;
            while (container->GetNumChildren() > 0 && (haveFirst < firstId || haveFirst > lastId))
            {
                container->RemoveChild(container->GetFirstChild());
                ++haveFirst;
            }
            while (container->GetNumChildren() > 0 && haveFirst + container->GetNumChildren() - 1 > lastId)
                container->RemoveChild(container->GetLastChild());
            const int kept = container->GetNumChildren();
            if (kept == 0)
                haveFirst = lastId + 1;
            const uint64_t haveLast = kept == 0 ? lastId : haveFirst + kept - 1;
            for (uint64_t id = haveFirst; id-- > firstId;)
                container->InsertBefore(makeLine(visible[id - firstId]), container->GetFirstChild());
            for (uint64_t id = haveLast + 1; id <= lastId; ++id)
                container->AppendChild(makeLine(visible[id - firstId]));
            state.shownFirstId = firstId;
        }
        if (total == 0)
        {
            state.viewFirst = state.viewShown = state.viewTotal = 0;
            if (state.scrollbar)
                state.scrollbar->SetClass("hidden", true);
            return;
        }

        // Lines below the anchor are rendered too, so their height is known when scrolling into them.
        const uint64_t shownLast = state.shownFirstId + static_cast<uint64_t>(container->GetNumChildren()) - 1;
        float below = 0.0f;
        for (uint64_t id = anchor + 1; id <= shownLast; ++id)
            below += heightOf(id);
        const float bottom = -(offset + below);
        if (bottom != state.linesBottom)
        {
            state.linesBottom = bottom;
            container->SetProperty(Rml::PropertyId::Bottom, Rml::Property(bottom, Rml::Unit::PX));
        }

        uint64_t top = anchor;
        float above = heightOf(anchor) - offset;
        while (above < avail && top > front)
            above += heightOf(--top);
        state.viewFirst = static_cast<int>(top - front);
        state.viewShown = static_cast<int>(anchor - top) + 1;
        state.viewTotal = total;
        if (state.scrollbar)
            state.scrollbar->SetClass("hidden", state.viewShown >= total && above <= avail + 0.5f);
    }

    // In pixels: min-height must shrink the track the thumb moves along, or it overruns the end.
    void UpdateThumb()
    {
        State& state = GetState();
        if (!state.scrollbar || !state.thumb || state.viewTotal <= state.viewShown)
            return;
        const float track = state.scrollbar->GetClientHeight();
        if (track <= 0.0f)
            return;
        const float minHeight = std::min(Rml::ResolveValue(state.thumb->GetComputedValues().min_height(), track), track);
        const float height = std::max(track * state.viewShown / state.viewTotal, minHeight);
        const float fraction = static_cast<float>(state.viewFirst) / static_cast<float>(state.viewTotal - state.viewShown);
        const float top = std::round((track - height) * std::clamp(fraction, 0.0f, 1.0f));
        if (top == state.thumbTop && height == state.thumbHeight)
            return;
        state.thumbTop = top;
        state.thumbHeight = height;
        state.thumb->SetProperty(Rml::PropertyId::Top, Rml::Property(top, Rml::Unit::PX));
        state.thumb->SetProperty(Rml::PropertyId::Height, Rml::Property(height, Rml::Unit::PX));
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
    ConsoleRegisterVariable(name, help, ConsoleVariable{ [value]
                                            { return std::string(*value ? "1" : "0"); }, [value, onChanged](const std::string& text)
                                            {
            if (!ConsoleParseBool(text, *value))
                return false;
            if (onChanged)
                onChanged();
            return true; } });
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, int* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{ [value]
                                            { return std::to_string(*value); }, [value, onChanged](const std::string& text)
                                            {
            char* end = nullptr;
            const long parsed = std::strtol(text.c_str(), &end, 10);
            if (end == text.c_str() || *end)
                return false;
            *value = static_cast<int>(parsed);
            if (onChanged)
                onChanged();
            return true; } });
}

void ConsoleRegisterVariable(const std::string& name, const std::string& help, float* value, std::function<void()> onChanged)
{
    ConsoleRegisterVariable(name, help, ConsoleVariable{ [value]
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
    ConsoleRegisterVariable(name, help, ConsoleVariable{ [value]
                                            { return *value; }, [value, onChanged](const std::string& text)
                                            {
            *value = text;
            if (onChanged)
                onChanged();
            return true; } });
}

bool ConsoleParseBool(const std::string& text, bool& out)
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
    ++state.linesVersion;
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
    state.anchorLineId = 0;
    state.anchorOffset = 0.0f;
    ++state.linesVersion;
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
    State& state = GetState();
    state.open = open;
    if (open)
        state.loadFailed = false; // an explicit request retries a failed load once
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
                ConsoleSetOpen(!state.open);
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
            state.anchorLineId = 0;
            state.anchorOffset = 0.0f;
            state.pendingScroll = 0.0f;
            state.document->PullToFront();
        }
        if (state.input && ui.GetContext()->GetFocusElement() != state.input)
            state.input->Focus();
        RefreshLog();
        UpdateThumb();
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
