#pragma once

#include <list>
#include <string>
#include <iostream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <atomic>

#include <glm/vec4.hpp>

#ifdef __EMSCRIPTEN__
    #include <GLES3/gl3.h>
#else
    #include <GL/glew.h>
#endif
#include <SDL.h>

#include "Utils.hpp"
#include "Drivers.hpp"
#include "TextureRGBA8.hpp"
#include "Renderer.hpp"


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
            const auto& GetTexture() const { return texture; }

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
            TextureRGBA8 texture;
            std::unique_ptr<Grid3DSimulator> sim;

            //Data that goes between worker thread and main thread, requiring a mutex around it.
            struct ThreadMessaging
            {
                glm::ivec2 RenderRes = { 1, 1 };
                Rendering::Settings RenderSettings;

                bool RequestRerender = false,
                     RequestSimFinish = false;
                int RequestSimTicks = 0;

                xt::xtensor<glm::u8vec4, 2> FinishedRender;
                bool HasNewFrame = false;

                //The kill signal is an odd duck: it is read without locking,
                //  but must be written to with 'lock->setSignalToTrue->notify'
                //  because there are bits of the worker thread that look like 'lock->quitIfSignaled->waitForNotify'.
                std::atomic<bool> KillSignal = false;
            };
            ThreadMessaging threadMessages;
            std::atomic<float> threadRenderProgress = 1.0f;
            std::mutex threadMutex;
            std::condition_variable threadWorkerWakeup;
            std::thread thread;

            void WorkLoop_WorkerThread();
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