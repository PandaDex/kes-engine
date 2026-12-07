// GPU smoke test for IRenderer::InitEmbedded, RenderDebug and frame capture.
// Renders into a child of a hidden window on every available backend.
// Not registered with ctest: it needs a GPU. Optional argv[1]: folder for .ppm dumps.
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include "asset_system.h"
#include "camera.h"
#include "file_paths.h"
#include "render_backend.h"
#include "scene.h"

namespace
{
    int gFailures = 0;

    void Check(bool condition, const char* backend, const char* what)
    {
        std::printf("[%s] %s: %s\n", backend, condition ? "ok  " : "FAIL", what);
        if (!condition)
            ++gFailures;
    }

    struct Pixel
    {
        int r, g, b;
    };

    Pixel ReadPixel(const std::vector<uint8_t>& rgba, int width, int x, int y)
    {
        const size_t i = (static_cast<size_t>(y) * width + x) * 4;
        return { rgba[i], rgba[i + 1], rgba[i + 2] };
    }

    bool Near(Pixel p, int r, int g, int b, int tolerance = 4)
    {
        return std::abs(p.r - r) <= tolerance && std::abs(p.g - g) <= tolerance && std::abs(p.b - b) <= tolerance;
    }

    // World point -> backbuffer pixel (top-left origin).
    void Project(const float* viewProj, float x, float y, float z, int width, int height, int& outX, int& outY)
    {
        const float v[4] = { x, y, z, 1.0f };
        float clip[4] = {};
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                clip[j] += v[i] * viewProj[i * 4 + j];
        outX = static_cast<int>((clip[0] / clip[3] * 0.5f + 0.5f) * width);
        outY = static_cast<int>((0.5f - clip[1] / clip[3] * 0.5f) * height);
    }

    void AddQuad(DebugDrawList& list, float x0, float x1, float y0, float y1, float z, const uint8_t color[4], float occludedAlpha)
    {
        DebugDrawBatch batch;
        batch.topology = DebugTopology::Triangles;
        batch.firstVertex = static_cast<uint32_t>(list.vertices.size());
        batch.vertexCount = 6;
        batch.occludedAlpha = occludedAlpha;
        const float corners[6][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y0 }, { x1, y1 }, { x0, y1 } };
        for (const auto& c : corners)
        {
            DebugVertex v;
            v.x = c[0];
            v.y = c[1];
            v.z = z;
            for (int i = 0; i < 4; ++i)
                v.color[i] = color[i];
            list.vertices.push_back(v);
        }
        list.batches.push_back(batch);
    }

    void AddLine(DebugDrawList& list, float x0, float x1, float y, float z, const uint8_t color[4], float occludedAlpha)
    {
        DebugDrawBatch batch;
        batch.topology = DebugTopology::Lines;
        batch.firstVertex = static_cast<uint32_t>(list.vertices.size());
        batch.vertexCount = 2;
        batch.occludedAlpha = occludedAlpha;
        for (float x : { x0, x1 })
        {
            DebugVertex v;
            v.x = x;
            v.y = y;
            v.z = z;
            for (int i = 0; i < 4; ++i)
                v.color[i] = color[i];
            list.vertices.push_back(v);
        }
        list.batches.push_back(batch);
    }

    void DumpPpm(const std::string& folder, const std::string& name, const std::vector<uint8_t>& rgba, int width, int height)
    {
        if (folder.empty())
            return;
        const std::string path = folder + "/" + name + ".ppm";
        FILE* file = std::fopen(path.c_str(), "wb");
        if (!file)
            return;
        std::fprintf(file, "P6\n%d %d\n255\n", width, height);
        for (size_t i = 0; i < rgba.size(); i += 4)
            std::fwrite(&rgba[i], 1, 3, file);
        std::fclose(file);
    }

    HWND CreateHostWindows(HWND& outParent, int width, int height)
    {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"KesEmbeddedSmoke";
        RegisterClassW(&wc);
        // The parent is never shown; the child stands in for an editor viewport widget.
        outParent = CreateWindowExW(0, wc.lpszClassName, L"kes embedded smoke", WS_OVERLAPPEDWINDOW,
            0, 0, width + 64, height + 64, nullptr, nullptr, wc.hInstance, nullptr);
        return CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, width, height, outParent, nullptr, wc.hInstance, nullptr);
    }

    void RunBackend(RendererBackend backend, const std::string& dumpFolder)
    {
        const char* name = RendererBackendName(backend);
        int width = 256;
        int height = 256;
        HWND parent = nullptr;
        HWND child = CreateHostWindows(parent, width, height);
        if (!child)
        {
            Check(false, name, "create host window");
            return;
        }

        AssetSystem assets;
        Scene scene;
        SceneObject cube;
        cube.mesh = assets.CreateCubeMesh(); // -1..1
        scene.CreateObject(cube);
        Light sun;
        sun.type = LightType::Directional;
        sun.transform.rotation = { 40.0f, 30.0f, 0.0f };
        scene.CreateLight(sun);
            scene.ResolvePostProcess();

        Camera camera; // z = -6 looking down +z

        AppConfig config;
        config.windowWidth = config.renderWidth = width;
        config.windowHeight = config.renderHeight = height;
        config.vsync = false;

        std::unique_ptr<IRenderer> renderer = CreateRenderer(backend);
        NativeRenderSurface surface;
        surface.window = child;
        const bool initOk = renderer && renderer->InitEmbedded(surface, config);
        Check(initOk, name, "InitEmbedded");
        if (!initOk)
        {
            DestroyWindow(parent);
            return;
        }
        renderer->SetVSync(false);

        GraphicsOptions options = renderer->GetGraphicsOptions();
        options.depthPrepass = true;
        options.motionBlur = false;
        options.depthOfField = false;
        options.screenSpaceReflections = false;
        options.ambientOcclusion = false;
        options.contactShadows = false;
        options.bloom = false;
        renderer->SetGraphicsOptions(options);
        renderer->PreloadAssets(assets);

        const uint8_t red[4] = { 255, 0, 0, 255 };
        const uint8_t green[4] = { 0, 255, 0, 255 };
        const uint8_t blue[4] = { 0, 0, 255, 255 };
        DebugDrawList list;
        AddQuad(list, -6.0f, 6.0f, -0.15f, 0.15f, 2.0f, red, 0.0f); // behind the cube, hidden there
        AddQuad(list, -6.0f, 6.0f, 0.5f, 0.7f, 2.0f, green, 1.0f); // behind the cube, drawn on top
        AddLine(list, -6.0f, 6.0f, -0.6f, -2.0f, blue, 0.0f); // in front of the cube

        auto renderFrames = [&](int frames, std::vector<uint8_t>& outRgba, int& outW, int& outH)
        {
            bool captured = false;
            for (int i = 0; i < frames; ++i)
            {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                    DispatchMessageW(&msg);
                SceneState state;
                state.deltaTime = 1.0f / 60.0f;
                renderer->RenderScene(state, camera, scene, assets);
                renderer->BeginBackbufferOverlay();
                renderer->RenderDebug(list);
                renderer->RenderUi(UiDrawList{});
                const bool last = i == frames - 1;
                if (last)
                    renderer->RequestCapture();
                renderer->Present();
                if (last)
                    captured = renderer->TakeCapture(outRgba, outW, outH);
            }
            return captured && renderer->GetFatalError().empty();
        };

        CameraViewData view;
        std::vector<uint8_t> rgba;
        int capW = 0;
        int capH = 0;
        bool captured = renderFrames(4, rgba, capW, capH);
        Check(captured, name, "TakeCapture after Present");
        Check(capW == width && capH == height, name, "capture size matches the window");
        if (captured && capW == width && capH == height)
        {
            DumpPpm(dumpFolder, std::string(name) + "_prepass", rgba, capW, capH);
            CameraBuildMatrices(camera, static_cast<float>(width) / height, view);
            int x, y;
            Project(view.viewProjection, 0.0f, 0.0f, 2.0f, width, height, x, y);
            const Pixel redCenter = ReadPixel(rgba, capW, x, y);
            Check(!Near(redCenter, 255, 0, 0, 40), name, "occludedAlpha 0 quad hidden behind the cube");
            Project(view.viewProjection, 4.5f, 0.0f, 2.0f, width, height, x, y);
            Check(Near(ReadPixel(rgba, capW, x, y), 255, 0, 0), name, "same quad visible beside the cube, exact color");
            Project(view.viewProjection, 0.0f, 0.6f, 2.0f, width, height, x, y);
            Check(Near(ReadPixel(rgba, capW, x, y), 0, 255, 0), name, "occludedAlpha 1 quad drawn over the cube");
            Project(view.viewProjection, 0.0f, -0.6f, -2.0f, width, height, x, y);
            bool blueFound = false;
            for (int dy = -2; dy <= 2 && !blueFound; ++dy)
                blueFound = y + dy >= 0 && y + dy < capH && Near(ReadPixel(rgba, capW, x, y + dy), 0, 0, 255);
            Check(blueFound, name, "line in front of the cube visible");
            std::printf("[%s]      cube pixel under hidden quad: %d %d %d\n", name, redCenter.r, redCenter.g, redCenter.b);
        }

        // UpdateMesh: the renderer must drop the old buffers and draw the new geometry.
        {
            MeshData moved = *assets.GetMesh(cube.mesh);
            for (MeshVertex& v : moved.vertices)
                v.px += 3.0f;
            assets.UpdateMesh(cube.mesh, std::move(moved));
            captured = renderFrames(2, rgba, capW, capH);
            if (captured && capW == width && capH == height)
            {
                int x, y;
                Project(view.viewProjection, 0.0f, 0.0f, 2.0f, width, height, x, y);
                Check(Near(ReadPixel(rgba, capW, x, y), 255, 0, 0), name, "UpdateMesh moved the cube (quad no longer hidden)");
                Project(view.viewProjection, 3.0f, 0.0f, -1.0f, width, height, x, y);
                Check(!Near(ReadPixel(rgba, capW, x, y), 255, 0, 0, 40), name, "UpdateMesh: moved cube hides the quad");
            }
            else
                Check(false, name, "capture after UpdateMesh");
        }

        // Without the prepass every batch is drawn on top.
        options.depthPrepass = false;
        renderer->SetGraphicsOptions(options);
        captured = renderFrames(2, rgba, capW, capH);
        Check(captured, name, "capture without prepass");
        if (captured && capW == width && capH == height)
        {
            DumpPpm(dumpFolder, std::string(name) + "_noprepass", rgba, capW, capH);
            int x, y;
            Project(view.viewProjection, 0.0f, 0.0f, 2.0f, width, height, x, y);
            Check(Near(ReadPixel(rgba, capW, x, y), 255, 0, 0), name, "no prepass: hidden quad drawn on top");
        }

        // Resize like a widget would.
        width = 320;
        height = 200;
        SetWindowPos(child, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOMOVE);
        renderer->Resize(width, height);
        renderer->SetRenderResolution(width, height);
        captured = renderFrames(2, rgba, capW, capH);
        Check(captured && capW == width && capH == height, name, "capture after Resize has the new size");
        if (captured)
            DumpPpm(dumpFolder, std::string(name) + "_resized", rgba, capW, capH);

        Check(renderer->GetFatalError().empty(), name, "no fatal GPU error");
        renderer->Shutdown();
        renderer.reset();
        DestroyWindow(parent);
    }
}

int main(int argc, char** argv)
{
    const std::string dumpFolder = argc > 1 ? argv[1] : "";
    const std::filesystem::path content = GetExecutableDirectory() / "content";
    SetAssetRootOverride(content.string().c_str());

    for (RendererBackend backend : GetAvailableRendererBackends())
        RunBackend(backend, dumpFolder);

    std::printf(gFailures == 0 ? "all checks passed\n" : "%d check(s) failed\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
