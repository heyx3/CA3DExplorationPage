#pragma once

#include <cstdint>
#include <memory>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/type_precision.hpp>

#include <xtensor/containers/xtensor.hpp>


namespace CALevelGen
{
    //Interface for displaying a Dear ImGUI editor to tweak a CA-based simulation based on some previous one.
    class Grid3DTweaker
    {
    public:

        virtual ~Grid3DTweaker() = default;

        //Runs this instance's editor.
        virtual void RunEditor() = 0;
        //Starts a new simulation with the tweaks from this class's editing.
        virtual std::unique_ptr<class Grid3DSimulator> StartNewRun(uint64_t seed) const = 0;
    };
    //Generalized interface for updating and coloring a CA-based simulation.
    class Grid3DSimulator
    {
    public:
        virtual ~Grid3DSimulator() = default;

        virtual const xt::xtensor<bool, 3>& GetGridOpacity() const = 0;

        //Returns whether there was any more simulation to be done
        //   (i.e. whether it was not already finished).
        virtual bool Tick() = 0;
        //Jumps to the end of the sim (by default, calls Tick() until it returns false).
        //After this, all calls to Tick() should return false.
        //Returns whether there was any more simulation to be done
        //   (i.e. whether it was not already finished).
        virtual bool Finish()
        {
            if (!Tick())
                return false;

            while (true)
                if (!Tick())
                    return true;
        }

        virtual glm::vec3 GetColorOfOpaqueCell(const glm::ivec3& idx) const { return glm::vec3(0.5, 0.5, 0.3); }
        virtual std::unique_ptr<Grid3DTweaker> StartTweaking() const = 0;

        //Called during GUI logic when visualizing this simulator in detal.
        //Recommend lazy-instantiating any needed resources, as this visualizer isn't always used.
        virtual void VisualizeDetailsInGUI() const { }
    };
}