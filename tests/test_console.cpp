#include "test_framework.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include "console.h"
#include "engine_configuration.h"
#include "file_paths.h"
#include "fps_panel.h"
#include "render_backend.h"
#include "ui_system.h"

namespace
{
    class NullRenderer final : public IRenderer
    {
    public:
        RendererBackend GetBackend() const override { return RendererBackend::Auto; }
        bool Init(SDL_Window*, const AppConfig&) override { return true; }
        void Shutdown() override {}
        bool Resize(int, int) override { return true; }
        bool SetRenderResolution(int, int) override { return true; }
        void SetVSync(bool) override {}
        bool IsVSyncEnabled() const override { return false; }
        void SetGraphicsOptions(const GraphicsOptions&) override {}
        GraphicsOptions GetGraphicsOptions() const override { return {}; }
        void RenderScene(const SceneState&, const Camera&, const Scene&, const AssetSystem&) override {}
        void BeginBackbufferOverlay() override {}
        UiTextureHandle CreateUiTexture(int, int, const uint8_t*) override { return ++next; }
        void DestroyUiTexture(UiTextureHandle) override {}
        void RenderUi(const UiDrawList&) override {}
        void Present() override {}
        const std::string& GetFatalError() const override { return error; }
        UiTextureHandle next = 0;
        std::string error;
    };

    struct OffscreenConsole
    {
        SDL_Window* window = nullptr;
        NullRenderer renderer;
        UiSystem ui;

        OffscreenConsole()
        {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
            REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
            window = SDL_CreateWindow("console test", 1280, 720, SDL_WINDOW_HIDDEN);
            REQUIRE(window != nullptr);
            const std::string roots = KES_TEST_CONTENT_DIRS;
            SetAssetRootOverride(roots.substr(roots.find('|') + 1).c_str());
            REQUIRE(ui.Init(window, &renderer, 1280, 720));
            ui.SetInputEnabled(true);
        }

        ~OffscreenConsole()
        {
            ConsoleShutdown(ui);
            ui.Shutdown();
            SDL_DestroyWindow(window);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
            SetAssetRootOverride("");
        }

        void Frame()
        {
            ConsoleUpdate(ui);
            ui.Update();
        }

        Rml::ElementDocument* Document() { return ui.GetDocument("engine/ui/console.rml"); }

        Rml::ElementFormControlInput* Input()
        {
            return rmlui_dynamic_cast<Rml::ElementFormControlInput*>(Document()->GetElementById("input"));
        }

        void Key(Rml::Input::KeyIdentifier key)
        {
            Rml::Dictionary parameters;
            parameters["key_identifier"] = static_cast<int>(key);
            Input()->DispatchEvent(Rml::EventId::Keydown, parameters);
        }

        void Type(const std::string& text)
        {
            Input()->SetValue(text);
            Input()->DispatchEvent(Rml::EventId::Change, Rml::Dictionary{});
        }
    };

    bool LastLineIs(const std::string& text)
    {
        const std::vector<std::string> lines = ConsoleGetLines();
        return !lines.empty() && lines.back() == text;
    }
}

TEST_CASE("console: variables, commands, toggles and chained lines")
{
    bool flag = false;
    float scale = 1.0f;
    int calls = 0;
    std::vector<std::string> received;
    ConsoleRegisterVariable("test_flag", "a flag", &flag);
    ConsoleRegisterVariable("test_scale", "a scale", &scale);
    ConsoleRegisterCommand("test_cmd", "a command", [&](const ConsoleArgs& args)
    {
        ++calls;
        received = args;
    });

    ConsoleExecute("test_flag 1; TEST_SCALE 0.25");
    CHECK(flag);
    CHECK(scale == 0.25f);
    ConsoleExecute("test_scale");
    CHECK(LastLineIs("test_scale = 0.25  - a scale"));
    ConsoleExecute("test_scale abc");
    CHECK(scale == 0.25f);
    CHECK(LastLineIs("Invalid value for test_scale: abc"));
    ConsoleExecute("toggle test_flag");
    CHECK(!flag);

    ConsoleRegisterVariable("test_readonly", "", ConsoleVariable{ [] { return std::string("1"); }, {} });
    ConsoleExecute("toggle test_readonly");
    CHECK(LastLineIs("test_readonly can't be changed"));
    ConsoleUnregister("test_readonly");

    ConsoleExecute("test_cmd one \"two words\" ;");
    CHECK(calls == 1);
    REQUIRE(received.size() == 2);
    CHECK(received[1] == "two words");

    ConsoleExecute("no_such_thing");
    CHECK(LastLineIs("Unknown command: no_such_thing"));

    const std::vector<std::string> matches = ConsoleComplete("TEST_");
    REQUIRE(matches.size() == 3);
    CHECK(matches[0] == "test_cmd");

    ConsoleUnregister("test_flag");
    ConsoleUnregister("test_scale");
    ConsoleUnregister("test_cmd");
    CHECK(ConsoleComplete("test_").empty());
    CHECK(!ConsoleComplete("help").empty());
}

TEST_CASE("console: the rml document runs typed lines, completes and keeps history")
{
    OffscreenConsole console;
    int runs = 0;
    ConsoleRegisterCommand("test_run", "counts runs", [&](const ConsoleArgs&) { ++runs; });
    ConsoleClear();
    ConsolePrint("before open");

    ConsoleSetOpen(true);
    console.Frame();
    Rml::ElementDocument* document = console.Document();
    REQUIRE(document != nullptr);
    CHECK(document->IsVisible());
    Rml::Element* log = document->GetElementById("log-lines");
    REQUIRE(log != nullptr);
    REQUIRE(log->GetNumChildren() >= 1);
    Rml::Element* first = log->GetChild(0);
    REQUIRE(first->GetNumChildren() == 2);
    CHECK(first->GetChild(0)->IsClassSet("time"));
    CHECK(first->GetChild(1)->GetInnerRML() == "before open");

    console.Type("test_r");
    console.Frame();
    Rml::Element* suggestions = document->GetElementById("suggestions");
    REQUIRE(suggestions->GetNumChildren() == 1);
    console.Key(Rml::Input::KI_TAB);
    CHECK(console.Input()->GetValue() == "test_run ");

    console.Key(Rml::Input::KI_RETURN);
    console.Frame();
    CHECK(runs == 1);
    CHECK(console.Input()->GetValue().empty());

    console.Key(Rml::Input::KI_UP);
    CHECK(console.Input()->GetValue() == "test_run ");

    console.Type("<b>markup</b>");
    console.Key(Rml::Input::KI_RETURN);
    console.Frame();
    Rml::Element* echoed = log->GetChild(log->GetNumChildren() - 2);
    CHECK(echoed->GetLastChild()->GetNumChildren() == 1);

    ConsolePrint("[UI] tagged");
    SDL_Delay(40);
    console.Frame();
    Rml::Element* tagged = log->GetLastChild();
    REQUIRE(tagged->GetNumChildren() == 3);
    CHECK(tagged->GetChild(1)->GetInnerRML() == "[UI]");
    CHECK(tagged->GetChild(2)->GetInnerRML() == "tagged");

    console.Key(Rml::Input::KI_ESCAPE);
    CHECK(!ConsoleIsOpen());
    console.Frame();
    CHECK(!document->IsVisible());
    ConsoleUnregister("test_run");
}

#if ENGINE_ALLOW_DEBUG_MODE
TEST_CASE("console: the grave key toggles it and its character is not typed")
{
    ConsoleSetOpen(false);
    SDL_Event key = {};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.scancode = SDL_SCANCODE_GRAVE;
    CHECK(ConsoleProcessEvent(key));
    CHECK(ConsoleIsOpen());

    SDL_Event text = {};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "`";
    CHECK(ConsoleProcessEvent(text));
    CHECK(!ConsoleProcessEvent(text));

    CHECK(ConsoleProcessEvent(key));
    CHECK(!ConsoleIsOpen());
}
#endif

TEST_CASE("fps panel: c_showfps shows its own document, which fills its graph")
{
    OffscreenConsole console;
    ConsoleRegisterVariable("c_showfps", "Show the FPS panel", ConsoleVariable{
        [] { return std::string(FpsPanelIsVisible() ? "1" : "0"); },
        [](const std::string& text)
        {
            bool show = false;
            if (!ConsoleParseBool(text, show))
                return false;
            FpsPanelSetVisible(show);
            return true;
        } });
    ConsoleExecute("toggle c_showfps");
    CHECK(FpsPanelIsVisible());
    ConsoleExecute("c_showfps");
    CHECK(LastLineIs("c_showfps = 1  - Show the FPS panel"));
    FpsPanelUpdate(console.ui);
    Rml::ElementDocument* document = console.ui.GetDocument("engine/ui/fps.rml");
    REQUIRE(document != nullptr);
    CHECK(document->IsVisible());
    CHECK(console.Document() == nullptr);
    Rml::Element* graph = document->GetElementById("fps-graph");
    REQUIRE(graph != nullptr);

    const Uint64 start = SDL_GetTicks();
    while (SDL_GetTicks() - start < 400)
    {
        SDL_Delay(5);
        FpsPanelUpdate(console.ui);
        console.ui.Update();
    }
    CHECK(document->GetElementById("fps-value")->GetInnerRML() != "-");
    CHECK(document->GetElementById("fps-ms")->GetInnerRML().find("ms") != Rml::String::npos);
    console.ui.Render();

    ConsoleExecute("c_showfps off");
    FpsPanelUpdate(console.ui);
    CHECK(!document->IsVisible());
    FpsPanelShutdown(console.ui);
    ConsoleUnregister("c_showfps");
}

TEST_CASE("console: only the visible rows are in the log, and it scrolls back")
{
    OffscreenConsole console;
    ConsoleClear();
    for (int i = 0; i < 500; ++i)
        ConsolePrintf(ConsoleLineType::Info, "row %d", i);
    ConsoleSetOpen(true);
    console.Frame();
    console.Frame();
    Rml::ElementDocument* document = console.Document();
    REQUIRE(document != nullptr);
    Rml::Element* lines = document->GetElementById("log-lines");
    REQUIRE(lines != nullptr);
    const int rows = lines->GetNumChildren();
    CHECK(rows > 3);
    CHECK(rows < 60);
    CHECK(lines->GetLastChild()->GetLastChild()->GetInnerRML() == "row 499");

    console.Key(Rml::Input::KI_PRIOR);
    console.Frame();
    CHECK(lines->GetLastChild()->GetLastChild()->GetInnerRML() == "row " + std::to_string(499 - (rows - 1)));
    ConsolePrint("row 500");
    console.Frame();
    CHECK(lines->GetLastChild()->GetLastChild()->GetInnerRML() == "row " + std::to_string(499 - (rows - 1)));

    console.Key(Rml::Input::KI_NEXT);
    console.Key(Rml::Input::KI_NEXT);
    console.Frame();
    CHECK(lines->GetLastChild()->GetLastChild()->GetInnerRML() == "row 500");

    ConsoleSetOpen(false);
    console.Frame();
}
