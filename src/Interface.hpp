#pragma once

#include "utils.hpp"
#include "TextureRGBA8.hpp"
#include "Renderer.hpp"
#include "CA_LayeredMoore.hpp"

#include <list>
#include <string>
#include <iostream>
#include <thread>
#include <mutex>
#include <shared_mutex>
#include <chrono>
#include <atomic>

#include <glm/vec4.hpp>

#ifdef __EMSCRIPTEN__
    #include <GLES3/gl3.h>
#else
    #include <GL/glew.h>
#endif
#include <SDL.h>

#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_opengl3.h>


namespace CALevelGen
{
    //The core app logic, within a Dear ImGUI + OpenGL + SDL context.
    namespace Interface
    {
        //An OpenGL texture, displaying an ongoing CA generation which runs on a worker thread.
        class CASession
        {
        public:

            //Uniquely identifies this instance, e.g. for ImGui ID's.
            int ID = 0;
            std::string GuiTitle;

            //If simulation (or especially rendering) gets too slow,
            //   the queue of ticks to run can grow larger each frame!
            //This is a hard cap on how many ticks actually run in a single go-around --
            //   the rest of the ticks are dropped.
            int NMaxSimTicksPerIteration = 50;

            Rendering::Settings RenderSettings;
            Rendering::Viewport RenderView;
            const auto& GetTexture() const { return pixelsGPU; }

            CASession(int id, const std::string& guiTitle,
                      const glm::ivec2& viewResolution, std::unique_ptr<Grid3DSimulator>&& _sim);
            ~CASession();

            //Updates this session and enqueues the given number of simulation ticks.
            void Update(int nLogicTicks);
            //Enqueues a request to fully complete the simulator
            //   (infinite looping sims will cut themselves off).
            void Finish();

            //Draws this session in Dear ImGUI.
            void RunGUI();
            
            const auto& GetSim() const { return *sim; }

        private:
            xt::xtensor<glm::u8vec4, 2> pixelsCPU;
            std::shared_mutex pixelsCPUMutex;

            TextureRGBA8 pixelsGPU;
            std::unique_ptr<Grid3DSimulator> sim;

            std::thread workerThread;
            std::atomic<bool> workerThread_KillSignal, workerThread_KillCompleteSignal,
                              workerThread_HasRender, workerThread_FinishSim;
            std::atomic<int> workerThread_TicksLeft;
            std::atomic<glm::ivec2> workerThread_NewResolution = glm::ivec2{ 0, 0 };
            std::atomic<float> workerThread_RenderProgress;

            void WorkLoop_WorkerThread();
            void ExecuteRender_AnyThread(bool justClearIt = false);
            void UpdateTexture_MainThread();
        };

        //Top-level management of libraries (SDL, OpenGL, Dear ImGUI) using RAII.
        //Stored as a thread-local singleton for convenience
        //   (OpenGL and Dear ImGUI are locked to one and the same thread).
        //The singleton handle is created when you construct your App,
        //   and removed when you destruct it.
        class App
        {
        public:

            //Gets the app associated with the calling thread, or nullptr if one hasn't been made.
            static App* GetAppForThisThread();

            SDL_Window* window;
            SDL_GLContext glContext;

            float displayScale;
            glm::vec3 clearColor;

            App(glm::vec3 clearColor, bool* successFlag = nullptr);
            ~App();

            void StartFrame();
            void EndFrame();
        };

        //All the data driving the interface.
        class State
        {
        public:
            App& appContext;

            std::list<CASession> caSessions;
            int nextSessionID = 1;

            std::vector<std::tuple<std::unique_ptr<Grid3DTweaker>,
                                   int, std::string>>
                caTweakers;
            int nextTweakerID = 1;

            float elapsedSeconds = 0,
                  timeOfLastIteration = -1,
                  currentAvgFPS = -1,
                  genIterRate = 5;
            uint32_t seed = 0x4556a046;

            std::string warningMsg;


            State();
            ~State();

            //Updates app logic and issues Dear ImGUI commands.
            //Returns whether the app should keep running.
            bool Tick(float deltaSeconds);
        };
    }
}