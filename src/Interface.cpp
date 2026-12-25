#include "Interface.hpp"

#include "utils.hpp"
#include "Renderer.hpp"

#include <functional>
#include <glm/glm.hpp>
#include <glm/gtx/color_space.hpp>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_opengl3.h>

#ifdef __EMSCRIPTEN__
    #include <emscripten.h>
#endif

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


CASession::CASession(int id, const glm::ivec2& viewResolution,
                     std::unique_ptr<Grid3DSimulator>&& _sim)
    : pixelsCPU(std::array{ static_cast<size_t>(viewResolution.x), static_cast<size_t>(viewResolution.y) },
                glm::u8vec4(100, 100, 100, 255)),
      pixelsGPU(viewResolution.x, viewResolution.y, true, pixelsCPU),
      sim(std::move(_sim)),
      ID(id),
      workerThread_KillSignal(false),
      workerThread_KillCompleteSignal(false),
      workerThread_HasRender(false),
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

void CASession::WorkLoop_WorkerThread()
{
    //Note that the atomics were already initialized in the constructor.
    while (!workerThread_KillSignal)
    {
        while (!workerThread_KillSignal && workerThread_TicksLeft == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));

        //Update the grid.
        int nUpdatesToRun = workerThread_TicksLeft.exchange(0);
        bool needsRender = false;
        if (nUpdatesToRun == -1)
        {
            workerThread_RenderProgress = 0;
            needsRender = sim->Finish();
            workerThread_RenderProgress = UpdateProgressFraction;
        }
        else
        {
            workerThread_RenderProgress = 0;

            nUpdatesToRun = std::min(nUpdatesToRun, NMaxSimTicksPerIteration);
            for (int i = 0; i < nUpdatesToRun && !workerThread_KillSignal; ++i)
                needsRender |= sim->Tick();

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
    pixelsGPU.Update(pixelsCPU);
}

void CASession::GuiDrawImage(float scale) const
{
    auto cursorInitialPos = ImGui::GetCursorPos();
    pixelsGPU.DrawInImGui(scale);
    auto cursorFinalPos = ImGui::GetCursorPos();

    //If rendering is in progress, draw a progress bar overlaid on the image.
    float progress = workerThread_RenderProgress;
    if (progress < 1.0f) //Intentional exact comparison
    {
        ImGui::SetCursorPos(cursorInitialPos);

        float drawWidth = pixelsGPU.Width() * scale,
              drawHeight = pixelsGPU.Height() * scale;
        ImGui::SetNextItemWidth(drawWidth);
        ImGui::ProgressBar(progress, ImVec2(drawWidth, 0), "Rendering...");

        //Simply setting cursor to its final pos trips an assert, as it sits a bit outside the current window bounds.
        ImGui::SetCursorPos(cursorInitialPos);
        ImGui::Dummy(ImVec2(drawWidth, drawHeight));
    }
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
    : clearColor(_clearColor)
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
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();

    SDL_GL_DeleteContext(glContext);
    SDL_DestroyWindow(window);
    SDL_Quit();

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
        nextSessionID - 1,
        glm::ivec2(512, 512),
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
    appContext.StartFrame();
    ScopeCleanup _{ [&]() { appContext.EndFrame(); } };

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

    //Process timing and main-thread logic.
    elapsedSeconds += deltaSeconds;
    int nSimTicks = (elapsedSeconds - timeOfLastIteration) * genIterRate;
    if (nSimTicks > 0)
        timeOfLastIteration += nSimTicks / float(genIterRate);
    for (size_t sI = 0; sI < caSessions.size(); ++sI)
    {
        caSessions[sI].Update(nSimTicks);
        bool stayOpen = true;
        bool currentlyOpen = ImGui::Begin(
            (std::string("Sim ") + std::to_string(caSessions[sI].ID)).c_str(),
            &stayOpen,
            ImGuiWindowFlags_AlwaysAutoResize |
              ImGuiWindowFlags_NoResize |
              ImGuiWindowFlags_NoSavedSettings
        );

        //TODO: "tweak" button
        if (stayOpen && currentlyOpen)
            caSessions[sI].GuiDrawImage(0.5f);
        if (!stayOpen)
        {
            caSessions.erase(caSessions.begin() + sI);
            sI -= 1;
        }

        ImGui::End();
    }

    //Lay out the GUI.
    ImGui::Begin("Display"); {
        auto contentMaxWidth = ImGui::GetWindowContentRegionMax().x -
                                 ImGui::GetWindowContentRegionMin().x;
        float imgScale = static_cast<float>(contentMaxWidth) / caManager.GetTexture().Width();
        caManager.GuiDrawImage(imgScale);
    } ImGui::End();

    return true;
}