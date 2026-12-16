#include "fps_panel.h"
#include <algorithm>
#include <cstdio>
#include <RmlUi/Core.h>
#include <SDL3/SDL_timer.h>
#include "ui_system.h"

namespace
{
    constexpr const char* kDocumentPath = "engine/ui/fps.rml";
    constexpr const char* kGraphTag = "fpsgraph";
    constexpr int kGraphSamples = 120;
    constexpr double kTextInterval = 0.25;

    Rml::ColourbPremultiplied ParseColour(const Rml::Element& element, const char* attribute, Rml::Colourb fallback)
    {
        const Rml::String value = element.GetAttribute<Rml::String>(attribute, "");
        Rml::PropertyDictionary properties;
        if (!value.empty() && Rml::StyleSheetSpecification::ParsePropertyDeclaration(properties, "color", value))
        {
            if (const Rml::Property* property = properties.GetProperty(Rml::PropertyId::Color))
                fallback = property->Get<Rml::Colourb>();
        }
        return fallback.ToPremultiplied();
    }

    // One mesh for all bars: per-bar elements cost a transform, a class switch and a render call each.
    class FpsGraphElement final : public Rml::Element
    {
    public:
        RMLUI_RTTI_DeclareWithParent(FpsGraphElement, Rml::Element) explicit FpsGraphElement(const Rml::String& tag) : Rml::Element(tag) {}

        void SetSamples(const float* ms, int count, int head)
        {
            m_samples = ms;
            m_count = count;
            m_head = head;
            m_dirty = true;
        }

    protected:
        void OnAttributeChange(const Rml::ElementAttributes& changed) override
        {
            Rml::Element::OnAttributeChange(changed);
            m_maxMs = std::max(GetAttribute<float>("max-ms", 40.0f), 1.0f);
            m_ok = ParseColour(*this, "ok-color", Rml::Colourb(111, 174, 111));
            m_slow = ParseColour(*this, "slow-color", Rml::Colourb(240, 176, 80));
            m_bad = ParseColour(*this, "bad-color", Rml::Colourb(240, 112, 112));
            m_dirty = true;
        }

        void OnResize() override
        {
            Rml::Element::OnResize();
            m_dirty = true;
        }

        void OnRender() override
        {
            if (!m_samples || m_count <= 0)
                return;
            if (m_dirty)
            {
                Rml::Mesh mesh = m_geometry.Release(Rml::Geometry::ReleaseMode::ClearMesh);
                const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
                const float barWidth = size.x / m_count;
                for (int i = 0; i < m_count; ++i)
                {
                    const float ms = m_samples[(m_head + i) % m_count];
                    const float height = std::round(std::clamp(ms / m_maxMs, 0.0f, 1.0f) * size.y);
                    if (height <= 0.0f)
                        continue;
                    const Rml::ColourbPremultiplied colour = ms > 1000.0f / 29.0f ? m_bad : ms > 1000.0f / 59.0f ? m_slow
                                                                                                                 : m_ok;
                    const float x0 = std::round(i * barWidth), x1 = std::round((i + 1) * barWidth);
                    Rml::MeshUtilities::GenerateQuad(mesh, { x0, size.y - height }, { x1 - x0, height }, colour);
                }
                m_geometry = GetRenderManager()->MakeGeometry(std::move(mesh));
                m_dirty = false;
            }
            m_geometry.Render(GetAbsoluteOffset(Rml::BoxArea::Content));
        }

    private:
        const float* m_samples = nullptr;
        int m_count = 0;
        int m_head = 0;
        bool m_dirty = true;
        float m_maxMs = 40.0f;
        Rml::ColourbPremultiplied m_ok = Rml::Colourb(111, 174, 111).ToPremultiplied();
        Rml::ColourbPremultiplied m_slow = Rml::Colourb(240, 176, 80).ToPremultiplied();
        Rml::ColourbPremultiplied m_bad = Rml::Colourb(240, 112, 112).ToPremultiplied();
        Rml::Geometry m_geometry;
    };

    RMLUI_RTTI_Define(FpsGraphElement)

        Rml::ElementInstancerGeneric<FpsGraphElement> g_graphInstancer;

    struct State
    {
        bool visible = false;
        bool loadFailed = false;
        Rml::ElementDocument* document = nullptr;
        Rml::Element* value = nullptr;
        Rml::Element* ms = nullptr;
        FpsGraphElement* graph = nullptr;

        float frameMs[kGraphSamples] = {};
        int head = 0;
        Uint64 lastCounter = 0;
        double textElapsed = 0.0;
        int textFrames = 0;
        float textPeakMs = 0.0f;
    };

    State& GetState()
    {
        static State state;
        return state;
    }

    void BindDocument(Rml::ElementDocument* document)
    {
        State& state = GetState();
        state.document = document;
        state.value = document ? document->GetElementById("fps-value") : nullptr;
        state.ms = document ? document->GetElementById("fps-ms") : nullptr;
        state.graph = document ? rmlui_dynamic_cast<FpsGraphElement*>(document->GetElementById("fps-graph")) : nullptr;
    }

    void SampleFrame()
    {
        State& state = GetState();
        const Uint64 now = SDL_GetPerformanceCounter();
        if (state.lastCounter != 0)
        {
            const double seconds = static_cast<double>(now - state.lastCounter) / static_cast<double>(SDL_GetPerformanceFrequency());
            const float ms = static_cast<float>(seconds * 1000.0);
            state.frameMs[state.head] = ms;
            state.head = (state.head + 1) % kGraphSamples;
            state.textElapsed += seconds;
            ++state.textFrames;
            state.textPeakMs = std::max(state.textPeakMs, ms);
        }
        state.lastCounter = now;
    }

    void Refresh()
    {
        State& state = GetState();
        if (state.textElapsed >= kTextInterval && state.textFrames > 0)
        {
            char buffer[64];
            if (state.value)
            {
                std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(state.textFrames / state.textElapsed + 0.5));
                state.value->SetInnerRML(buffer);
            }
            if (state.ms)
            {
                std::snprintf(buffer, sizeof(buffer), "%.2f ms \xC2\xB7 max %.1f ms", state.textElapsed * 1000.0 / state.textFrames, state.textPeakMs);
                state.ms->SetInnerRML(buffer);
            }
            state.textElapsed = 0.0;
            state.textFrames = 0;
            state.textPeakMs = 0.0f;
        }

        if (state.graph)
            state.graph->SetSamples(state.frameMs, kGraphSamples, state.head);
    }
}

void FpsPanelSetVisible(bool visible)
{
    State& state = GetState();
    state.visible = visible;
    if (visible)
        state.loadFailed = false; // an explicit request retries a failed load once
}

bool FpsPanelIsVisible()
{
    return GetState().visible;
}

void FpsPanelUpdate(UiSystem& ui)
{
    State& state = GetState();
    SampleFrame();
    if (!ui.IsInitialized())
        return;
    Rml::ElementDocument* current = ui.GetDocument(kDocumentPath);
    if (current != state.document)
        BindDocument(current);
    if (!state.document)
    {
        if (!state.visible || state.loadFailed)
            return;
        if (Rml::Factory::GetElementInstancer(kGraphTag) != &g_graphInstancer)
            Rml::Factory::RegisterElementInstancer(kGraphTag, &g_graphInstancer);
        Rml::ElementDocument* document = ui.LoadDocument(kDocumentPath, false);
        state.loadFailed = !document;
        if (!document)
        {
            state.visible = false;
            return;
        }
        BindDocument(document);
    }

    if (state.visible)
    {
        if (!state.document->IsVisible())
        {
            // The text averages from here on; the graph keeps its history.
            state.textElapsed = 0.0;
            state.textFrames = 0;
            state.textPeakMs = 0.0f;
            if (state.value)
                state.value->SetInnerRML("-");
            if (state.ms)
                state.ms->SetInnerRML("");
            state.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        }
        Refresh();
    }
    else if (state.document->IsVisible())
        state.document->Hide();
}

void FpsPanelShutdown(UiSystem& ui)
{
    State& state = GetState();
    if (ui.IsInitialized())
    {
        if (Rml::ElementDocument* document = ui.GetDocument(kDocumentPath))
            ui.CloseDocument(document);
    }
    BindDocument(nullptr);
    state.visible = false;
    state.loadFailed = false;
}
