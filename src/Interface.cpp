#include "Interface.hpp"

#include <functional>
#include <glm/glm.hpp>
#include <glm/gtx/color_space.hpp>
#include "ImGuiAll.hpp"
#include <imgui_impl_sdl2.h>
#include <imgui_impl_opengl3.h>

#ifdef __EMSCRIPTEN__
    #include <emscripten.h>
#endif

#include "Utils.hpp"
#include "Renderer.hpp"
#include "CA_LayeredMoore.hpp"
using namespace CALevelGen;
using namespace CALevelGen::Interface;


namespace
{
    //The percentage of the CASession progress bar that's dedicated to sim update logic,
    //  as opposed to render logic.
    const float UpdateProgressFraction = 0.1f;
}

//In the browser, Dear ImGUI's settings (e.g. window layout) are kept in localStorage.
//All pages on one domain share localStorage, so we'll key it with this project's name.
//Storage may be blocked or full, in which case we simply give up on storing settings.
//
//This block defines the following JS-level functions:
//  * void saveGuiSettings(string contents)
//  * string loadGuiSettings()
#ifdef __EMSCRIPTEN__
    EM_JS_DEPS(guiSettings, "$UTF8ToString,$stringToNewUTF8");
    EM_JS(void, saveGuiSettings, (const char* ini), {
        try { localStorage.setItem("CALevelGen/imgui.ini", UTF8ToString(ini)); }
        catch (e) { console.warn("Couldn't save GUI settings:", e); }
    });
    //Returns null if there are no settings. Otherwise, you must free() the returned string.
    EM_JS(char*, loadGuiSettings, (), {
        try
        {
            const ini = localStorage.getItem("CALevelGen/imgui.ini");
            return ini ? stringToNewUTF8(ini) : 0;
        }
        catch (e)
        {
            console.warn("Couldn't load GUI settings:", e);
            return 0;
        }
    });
#endif


CASession::CASession(int id, const std::string& guiTitle,
                     const glm::ivec2& viewResolution,
                     std::unique_ptr<Grid3DSimulator>&& _sim)
    : texture(viewResolution.x, viewResolution.y, true,
              xt::xtensor<glm::u8vec4, 2>(std::array<size_t, 2>{ static_cast<size_t>(viewResolution.y), static_cast<size_t>(viewResolution.x) },
                                          glm::u8vec4(0, 0, 0, 255))),
      sim(std::move(_sim)),
      ID(id),  GuiTitle(guiTitle)
{
    threadMessages.RenderRes = viewResolution;
    thread = std::thread{ [this]() { WorkLoop_WorkerThread(); } };
}
CASession::~CASession()
{
    //We have to set the kill signal inside a lock, otherwise there is a race condition
    //   right in-between our 'enable kill signal' and 'notify wakeup'.
    {
        std::unique_lock lock(threadMutex);
        threadMessages.KillSignal = true;
        threadWorkerWakeup.notify_one();
    }

    thread.join();
}

void CASession::Update(int nLogicTicks)
{
    std::unique_lock lock(threadMutex);
    
    threadMessages.RequestSimTicks += nLogicTicks;

    if (RenderSettings != threadMessages.RenderSettings)
    {
        threadMessages.RenderSettings = RenderSettings;
        threadMessages.RequestRerender = true;
    }

    if (threadMessages.HasNewFrame)
    {
        const auto& render = threadMessages.FinishedRender;

        //Reallocate the GPU side if necessary, then upload the pixels.
        glm::ivec2 resCPU{ static_cast<int>(render.shape()[1]), static_cast<int>(render.shape()[0]) };
        if (resCPU != texture.Size())
            texture = { resCPU.x, resCPU.y, true, render };
        else
            texture.Update(render);

        threadMessages.HasNewFrame = false;
    }

    lock.unlock();
    threadWorkerWakeup.notify_one();
}
void CASession::Finish()
{
    std::unique_lock lock(threadMutex);
    threadMessages.RequestSimFinish = true;

    lock.unlock();
    threadWorkerWakeup.notify_one();
}

void CASession::WorkLoop_WorkerThread()
{
    xt::xtensor<glm::u8vec4, 2> backBuffer;
    while (true)
    {
        std::unique_lock lock(threadMutex);

        //Wait for something to do.
        threadWorkerWakeup.wait(lock, [&] {
            return threadMessages.KillSignal || threadMessages.RequestRerender ||
                   threadMessages.RequestSimTicks > 0 || threadMessages.RequestSimFinish;
        });
        if (threadMessages.KillSignal)
            break;

        //Consume the request/job data, then release the lock on that data.
        auto jobRes = threadMessages.RenderRes;
        auto jobSettings = threadMessages.RenderSettings;
        bool needsRender = std::exchange(threadMessages.RequestRerender, false),
             needsSimFinish = std::exchange(threadMessages.RequestSimFinish, false);
        int neededTicks = std::min(std::exchange(threadMessages.RequestSimTicks, 0),
                                   NMaxSimTicksPerIteration);
        lock.unlock();

        //Run the job:
        // 1) Reallocate the view if necessary.
        if (jobRes != glm::ivec2{ backBuffer.shape()[1], backBuffer.shape()[0] })
        {
            backBuffer = decltype(backBuffer){
                std::array{ static_cast<size_t>(jobRes.y), static_cast<size_t>(jobRes.x) },
                glm::u8vec4(150, 50, 150, 255)
            };
        }
        // 2) Simulate and/or finish the CA.
        threadRenderProgress = 0;
        if (needsSimFinish)
            needsRender = sim->Finish();
        else
            for (int i = 0; i < neededTicks && !threadMessages.KillSignal; ++i)
                needsRender |= sim->Tick();
        threadRenderProgress = UpdateProgressFraction;
        //  3) Re-render the scene.
        if (needsRender)
        {
            TraceGridIsometric(
                jobSettings, sim->GetGridOpacity(),
                std::bind_front(&Grid3DSimulator::GetColorOfOpaqueCell, sim.get()),
                backBuffer,
                [&](float p) { threadRenderProgress = glm::mix(UpdateProgressFraction, 1.0f, p); }
            );

            lock.lock();
            std::swap(threadMessages.FinishedRender, backBuffer);
            threadMessages.HasNewFrame = true;
        }
        else
        {
            threadRenderProgress = 1;
        }
    }
}

void CASession::RunGUI()
{
    const float TexScale = 1.0f;

    auto cursorInitialPos = ImGui::GetCursorPos();
    texture.DrawInImGui(TexScale);
    auto cursorFinalPos = ImGui::GetCursorPos();

    //If rendering is in progress, draw a progress bar overlaid on the image.
    float progress = threadRenderProgress;
    if (progress < 1.0f) //Intentional exact comparison
    {
        ImGui::SetCursorPos(cursorInitialPos);

        float drawWidth = texture.Width() * TexScale,
              drawHeight = texture.Height() * TexScale;
        ImGui::SetNextItemWidth(drawWidth);
        ImGui::ProgressBar(progress, ImVec2(drawWidth, 0), "Rendering...");

        //Push the cusor to its final postion with a dummy, because
        //  directly setting the cursor there trips an assert in Dear ImGUI.
        ImGui::SetCursorPos(cursorInitialPos);
        ImGui::Dummy(ImVec2(drawWidth, drawHeight));
    }

    //Offer buttons to re-render at higher resolution.
    auto upscale = [&](int scale)
    {
        std::unique_lock lock(threadMutex);

        auto newRes = threadMessages.RenderRes;
        if (scale > 0)
            newRes *= scale;
        else if (scale < 0)
            newRes /= -scale;
        newRes = glm::max(newRes, glm::ivec2{ 1, 1, });

        threadMessages.RenderRes = newRes;
        threadMessages.RequestRerender = true;

        lock.unlock();
        threadWorkerWakeup.notify_one();
    };
    //Upscale buttons:
    if (ImGui::Button("2x Resolution"))
        upscale(2);
    ImGui::SameLine(0, 10);
    if (ImGui::Button("3x"))
        upscale(3);
    ImGui::SameLine(0, 10);
    if (ImGui::Button("4x"))
        upscale(4);
    //
    ImGui::SameLine(0, 8);
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 8);
    ImGui::SameLine(0, 8);
    //Downscale buttons:
    if (ImGui::Button("/2"))
        upscale(-2);
    ImGui::SameLine(0, 10);
    if (ImGui::Button("/3"))
        upscale(-3);
    ImGui::SameLine(0, 10);
    if (ImGui::Button("/4"))
        upscale(-4);
    //
    ImGui::SameLine(0, 8);
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 8);
    ImGui::SameLine(0, 8);
    //Current res display:
    ImGui::Text("%ix%i", texture.Width(), texture.Height());

    ImGui::Dummy({ 0, 20 });

    //Edit the render settings.
    //Changes are automatically detected by Update() and lead to a redraw.
    RenderSettings.RunGUI();
}


namespace
{
    App*& GetThreadLocalAppHandle() { thread_local App* a = nullptr; return a; }
}
App* App::GetAppForThisThread()
{
    return GetThreadLocalAppHandle();
}

App::App(glm::vec3 _clearColor, bool* successFlag)
    : clearColor(_clearColor),
      window(nullptr),
      glContext(nullptr)
{
    //Update the singleton reference to hold this app.
    App*& threadLocalHandle = GetThreadLocalAppHandle();
    assert(threadLocalHandle == nullptr);
    threadLocalHandle = this;

    SDL_Init(SDL_INIT_VIDEO);
        
    displayScale = ImGui_ImplSDL2_GetContentScaleForDisplay(0);
    int surfaceWidth = static_cast<int>(1000 * displayScale),
        surfaceHeight = static_cast<int>(1000 * displayScale);

    auto windowFlags = static_cast<SDL_WindowFlags>(
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL
    );
    window = SDL_CreateWindow("CellularAutomata level generator",
        SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
        surfaceWidth, surfaceHeight, windowFlags);
    if (!window)
    {
        std::cerr << "Failed to create SDL window! " << SDL_GetError() << "\n";
        if (successFlag)
            *successFlag = false;
        return;
    }

    glContext = SDL_GL_CreateContext(window);

    #ifndef __EMSCRIPTEN__
        //GLEW can only load the GL functions once a context exists.
        GLenum glewResult = glewInit();
        if (glewResult != GLEW_OK)
        {
            std::cerr << "Failed to initialize GLEW! " << glewGetErrorString(glewResult) << "\n";
            if (successFlag)
                *successFlag = false;
            return;
        }
    #endif

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& guiIO = ImGui::GetIO();
    guiIO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    guiIO.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    //For an Emscripten build we are disabling file-system access,
    //   so don't attempt to do a fopen() of the imgui.ini file.
    //Instead, load the settings from localStorage; EndFrame() saves them.
    if (IsEmscripten)
        guiIO.IniFilename = nullptr;
    #ifdef __EMSCRIPTEN__
        //Save soon after each change, as the page could be closed at any time.
        guiIO.IniSavingRate = 1.0f;

        if (char* savedSettings = loadGuiSettings())
        {
            ImGui::LoadIniSettingsFromMemory(savedSettings);
            free(savedSettings);
        }
    #endif

    ImGui::StyleColorsDark();
    auto& guiStyle = ImGui::GetStyle();
    guiStyle.ScaleAllSizes(displayScale);
    guiStyle.FontScaleDpi = displayScale;

    ImGui_ImplSDL2_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init();

    if (successFlag)
        *successFlag = true;
}
App::~App()
{
    if (ImGui::GetCurrentContext())
    {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
    if (glContext)
    {
        SDL_GL_DeleteContext(glContext);
    }
    if (window)
    {
        SDL_DestroyWindow(window);
        SDL_Quit();
    }

    //Remove the singleton handle.
    App*& singletonHandle = GetThreadLocalAppHandle();
    assert(singletonHandle == this);
    singletonHandle = nullptr;
}

void App::StartFrame()
{
    //Set up the new frame.
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    //Let GUI windows dock to the edges and center of the app window.
    //Leave the empty center see-through, so the clear color is still visible.
    ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);

    glClearColor(clearColor.x, clearColor.y, clearColor.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}
void App::EndFrame()
{
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(window);

    #ifdef __EMSCRIPTEN__
        auto& guiIO = ImGui::GetIO();
        if (guiIO.WantSaveIniSettings)
        {
            saveGuiSettings(ImGui::SaveIniSettingsToMemory());
            guiIO.WantSaveIniSettings = false;
        }
    #endif
}


State::State()
    : appContext(*GetThreadLocalAppHandle())
{
    assert(GetThreadLocalAppHandle() != nullptr);

    caSessions.emplace_back(
        nextSessionID - 1, "Demo Sim",
        glm::ivec2(256, 256),
        std::make_unique<LayeredMoore::Simulator>(
            LayeredMoore::Generator{ },
            glm::ivec3(16, 16, 16),
            0x24abc3242342
        )
    );
}
State::~State()
{
    
}

bool State::Tick(float deltaSeconds)
{
    //Process OS/browser events.
    SDL_Event newEvent;
    auto hasEvent = static_cast<bool>(SDL_PollEvent(&newEvent));
    while (hasEvent)
    {
        if (!ImGui_ImplSDL2_ProcessEvent(&newEvent))
        {
            //Event wasn't swallowed by the GUI; handle it here.
            //NOTE: Do still check io.WantCaptureMouse and io.WantCaptureKeyboard.

            if (newEvent.type == SDL_QUIT || newEvent.type == SDL_APP_TERMINATING)
                return false;
        }

        hasEvent = static_cast<bool>(SDL_PollEvent(&newEvent));
    }

    //This frame setup must come *after* OS/browser event polling, to avoid input lag.
    appContext.StartFrame();
    ScopeCleanup _{ [&]() { appContext.EndFrame(); } };

    //Process timing.
    elapsedSeconds += deltaSeconds;
    int nSimTicks = (elapsedSeconds - timeOfLastIteration) * genIterRate;
    if (nSimTicks > 0)
        timeOfLastIteration += nSimTicks / float(genIterRate);

    //Display CA simulations.
    for (auto sIter = caSessions.begin(); sIter != caSessions.end(); )
    {
        sIter->Update(nSimTicks);
        bool stayOpen = true;
        bool currentlyOpen = ImGui::Begin(
            sIter->GuiTitle.c_str(),
            &stayOpen,
            ImGuiWindowFlags_AlwaysAutoResize |
              ImGuiWindowFlags_NoCollapse |
              ImGuiWindowFlags_NoSavedSettings
        );

        if (stayOpen && currentlyOpen)
        {
            if (ImGui::Button("Tweak"))
            {
                caTweakers.emplace_back(
                    sIter->GetSim().StartTweaking(),
                    nextTweakerID,
                    std::string("Tweak ") + std::to_string(nextTweakerID) +
                      " (from Sim " + std::to_string(sIter->ID) + ")"
                );
                nextTweakerID += 1;
            }
            sIter->RunGUI();
        }

        ImGui::End();

        if (stayOpen)
            sIter++;
        else
            sIter = caSessions.erase(sIter);
    }

    //Display tweaking instances.
    for (size_t tI = 0; tI < caTweakers.size(); ++tI)
    {
        auto& [tweaker, id, guiTitle] = caTweakers[tI];
        
        bool stayOpen = true;
        bool currentlyOpen = ImGui::Begin(
            guiTitle.c_str(),
            &stayOpen,
            ImGuiWindowFlags_AlwaysAutoResize |
              ImGuiWindowFlags_NoCollapse |
              ImGuiWindowFlags_NoSavedSettings
        );

        if (stayOpen && currentlyOpen)
        {
            tweaker->RunEditor();
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Horizontal, 8.0f);
            if (ImGui::Button("Generate"))
            {
                caSessions.emplace_back(
                    nextSessionID,
                    std::string("Sim ") + std::to_string(nextSessionID) +
                      " (from tweak " + std::to_string(id) + ")",
                    glm::ivec2{ 256, 256 },
                    tweaker->StartNewRun(ThreadLocalRng()())
                );
                nextSessionID += 1;
            }
        }
        if (!stayOpen)
        {
            caTweakers.erase(caTweakers.begin() + tI);
            tI -= 1;
        }

        ImGui::End();
    }

    return true;
}