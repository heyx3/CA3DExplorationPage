#include "Interface.hpp"

#include "utils.hpp"
#include "Renderer.hpp"

#include <functional>
#include <glm/glm.hpp>
#include <glm/gtx/color_space.hpp>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_opengl3.h>

using namespace CALevelGen;
using namespace CALevelGen::Interface;


namespace
{
    //The percentage of the CASession progress bar that's dedicated to sim update logic,
    //  as opposed to render logic.
    const float UpdateProgressFraction = 0.1f;
}

CASession::CASession(const glm::ivec2& viewResolution, std::unique_ptr<Grid3DSimulator>&& _sim)
    : pixelsCPU(std::array{ static_cast<size_t>(viewResolution.x), static_cast<size_t>(viewResolution.y) },
                glm::u8vec4(100, 100, 100, 255)),
      pixelsGPU(viewResolution.x, viewResolution.y, true, pixelsCPU),
      sim(std::move(_sim)),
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

    //Drain the worker thread's output until it notices the kill signal and closes.
    while (!workerThread_KillCompleteSignal || workerThread_HasRender)
    {
        workerThread_HasRender = false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    workerThread.join(); //Just for completeness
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
        nUpdatesToRun = std::min(nUpdatesToRun, NMaxSimTicksPerIteration);
        if (nUpdatesToRun > 0)
            workerThread_RenderProgress = UpdateProgressFraction;
        bool hasUpdates = false;
        for (int i = 0; i < nUpdatesToRun && !workerThread_KillSignal; ++i)
            hasUpdates |= sim->Tick();

        //Render the grid.
        while (!workerThread_KillSignal && workerThread_HasRender)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!workerThread_KillSignal && hasUpdates)
        {
            ExecuteRender_AnyThread();
            workerThread_HasRender = true;
        }
        else
        {
            workerThread_RenderProgress = 1.0f;
        }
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


App::App(glm::vec3 _clearColor, bool* successFlag)
    : clearColor(_clearColor)
{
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

    //For an Emscripten build we are disabling file-system access,
    //   so don't attempt to do a fopen() of the imgui.ini file.
    //You may load settings manually with LoadIniSettingsFromMemory().
    if (IsEmscripten)
        guiIO.IniFilename = nullptr;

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
}

void App::StartFrame()
{
    //Set up the new frame.
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    glClearColor(clearColor.x, clearColor.y, clearColor.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}
void App::EndFrame()
{
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(window);
}


State::State(App& _app)
    : appContext(_app),
      caManager(glm::ivec2(512, 512), std::make_unique<LayeredMoore::Simulator>(
                  LayeredMoore::Generator{ },
                  glm::ivec3(16, 16, 16),
                  0x24abc3242342, 0.3f
      ))
{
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
    if (hasEvent && !ImGui_ImplSDL2_ProcessEvent(&newEvent))
    {
        //Event wasn't swallowed by the GUI; handle it here.
        //NOTE: Do still check io.WantCaptureMouse and io.WantCaptureKeyboard.

        if (newEvent.type == SDL_QUIT || newEvent.type == SDL_APP_TERMINATING)
            return false;
    }

    elapsedSeconds += deltaSeconds;
    int nSimTicks = (elapsedSeconds - timeOfLastIteration) * genIterRate;
    if (nSimTicks > 0)
    {
        timeOfLastIteration += nSimTicks / float(genIterRate);
        caManager.Update(nSimTicks);
    }

    ImGui::Begin("Display"); {
        auto contentMaxWidth = ImGui::GetWindowContentRegionMax().x -
                                 ImGui::GetWindowContentRegionMin().x;
        float imgScale = static_cast<float>(contentMaxWidth) / caManager.GetTexture().Width();
        caManager.GuiDrawImage(imgScale);
    } ImGui::End();

    return true;
}