#include "Interface.hpp"

#include <functional>
#include <glm/glm.hpp>
#include <glm/gtx/color_space.hpp>
#include <imgui.h>
#include <imgui_internal.h>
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
    : pixelsCPU(std::array{ static_cast<size_t>(viewResolution.y), static_cast<size_t>(viewResolution.x) },
                glm::u8vec4(100, 100, 100, 255)),
      pixelsGPU(viewResolution.x, viewResolution.y, true, pixelsCPU),
      sim(std::move(_sim)),
      ID(id),
      GuiTitle(guiTitle),
      workerThread_KillSignal(false),
      workerThread_KillCompleteSignal(false),
      workerThread_HasRender(false),
      workerThread_FinishSim(false),
      workerThread_TicksLeft(0),
      workerThread_RenderProgress(1.0f)
{
    ExecuteRender_AnyThread(true);
    UpdateTexture_MainThread();
    workerThread = std::thread([this]() { WorkLoop_WorkerThread(); });
}
CASession::~CASession()
{
    workerThread_KillSignal = true;
    workerThread_TicksLeft = 0;
    workerThread.join();
}

void CASession::Update(int nLogicTicks)
{
    //Send sim ticks.
    if (nLogicTicks > 0)
        workerThread_TicksLeft += nLogicTicks;

    //Pull texture updates.
    if (workerThread_HasRender)
    {
        UpdateTexture_MainThread();
        workerThread_HasRender = false;
    }
}
void CASession::Finish()
{
    workerThread_FinishSim = true;

    if (workerThread_HasRender)
    {
        UpdateTexture_MainThread();
        workerThread_HasRender = false;
    }
}

void CASession::WorkLoop_WorkerThread()
{
    //Note that the atomics were already initialized in the constructor.
    while (!workerThread_KillSignal)
    {
        while (!workerThread_KillSignal && !workerThread_FinishSim &&
                workerThread_TicksLeft == 0 &&
                workerThread_NewResolution.load() == glm::ivec2{ 0, 0 })
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        bool needsRender = false,
             isFinishingUp = false;

        //Reallocate the render.
        auto newRes = workerThread_NewResolution.load();
        if (newRes != glm::ivec2{ 0, 0 })
        {
            std::shared_lock<std::shared_mutex> locker(pixelsCPUMutex);

            pixelsCPU = decltype(pixelsCPU){
                std::array{ static_cast<size_t>(newRes.y), static_cast<size_t>(newRes.x) },
                glm::u8vec4(150, 50, 150, 255)
            };
            needsRender = true;

            workerThread_NewResolution = glm::ivec2{ 0, 0 };
        }

        //Update the grid.
        if (workerThread_FinishSim)
        {
            workerThread_RenderProgress = 0;
            needsRender = sim->Finish();
            isFinishingUp = true;
            workerThread_RenderProgress = UpdateProgressFraction;
        }
        else
        {
            int nUpdatesToRun = workerThread_TicksLeft.exchange(0);
            workerThread_RenderProgress = 0;

            nUpdatesToRun = std::min(nUpdatesToRun, NMaxSimTicksPerIteration);
            for (int i = 0; i < nUpdatesToRun && !workerThread_KillSignal; ++i)
                needsRender |= sim->Tick();

            isFinishingUp = (nUpdatesToRun > 0) && !needsRender;
            workerThread_RenderProgress = UpdateProgressFraction;
        }

        //Render the grid, but wait until the previous render has been taken.
        while (!workerThread_KillSignal && workerThread_HasRender)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!workerThread_KillSignal && needsRender)
        {
            ExecuteRender_AnyThread();
            workerThread_HasRender = true;
        }
        workerThread_RenderProgress = 1;

        //If we just finished the sim, stop wasting resources on this thread.
        //UPDATE: actually we need to stick around in case there's a resolution change request.
        // if (isFinishingUp)
        //     workerThread_KillSignal = true;
    }

    assert(!workerThread_KillCompleteSignal);
    workerThread_KillCompleteSignal = true;
}
void CASession::ExecuteRender_AnyThread(bool justClearIt)
{
    std::unique_lock<std::shared_mutex> locker(pixelsCPUMutex);

    if (justClearIt)
    {
        pixelsCPU.fill(glm::u8vec4(128, 160, 120, 128));
        return;
    }
    
    TraceGridIsometric(RenderView, RenderSettings, sim->GetGridOpacity(),
                       std::bind_front(&Grid3DSimulator::GetColorOfOpaqueCell, sim.get()),
                       pixelsCPU,
                       [&](float p) { workerThread_RenderProgress = glm::mix(UpdateProgressFraction, 1.0f, p); });
}
void CASession::UpdateTexture_MainThread()
{
    std::shared_lock<std::shared_mutex> locker(pixelsCPUMutex);

    //Reallocate the GPU side if necessary, then upload the pixels.
    glm::ivec2 resCPU{ static_cast<int>(pixelsCPU.shape()[1]), static_cast<int>(pixelsCPU.shape()[0]) };
    if (resCPU != pixelsGPU.Size())
        pixelsGPU = { resCPU.x, resCPU.y, true, pixelsCPU };
    else
        pixelsGPU.Update(pixelsCPU);
}

void CASession::RunGUI()
{
    const float TexScale = 1.0f;

    auto cursorInitialPos = ImGui::GetCursorPos();
    pixelsGPU.DrawInImGui(TexScale);
    auto cursorFinalPos = ImGui::GetCursorPos();

    //If rendering is in progress, draw a progress bar overlaid on the image.
    float progress = workerThread_RenderProgress;
    if (progress < 1.0f) //Intentional exact comparison
    {
        ImGui::SetCursorPos(cursorInitialPos);

        float drawWidth = pixelsGPU.Width() * TexScale,
              drawHeight = pixelsGPU.Height() * TexScale;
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
        //If the worker thread is still processing a previous request,
        //  silently ignore button input.
        //Don't actually disable/hide the UI because it'll show up as a very quick flicker.
        if (workerThread_NewResolution.load() != glm::ivec2{ 0, 0 })
            return;
        
        auto newRes = pixelsGPU.Size();
        if (scale > 0)
            newRes *= scale;
        else if (scale < 0)
            newRes /= -scale;
        newRes = glm::max(newRes, glm::ivec2{ 1, 1, });

        workerThread_NewResolution = newRes;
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
    ImGui::Text("%ix%i", pixelsGPU.Width(), pixelsGPU.Height());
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