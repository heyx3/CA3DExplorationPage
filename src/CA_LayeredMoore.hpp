#pragma once

#include <cstdint>
#include <array>
#include <tuple>
#include <utility>
#include <cassert>
#include <vector>
#include <memory>
#include <optional>
#include <string>
#include <algorithm>
#include <random>
#include <bitset>
#include <variant>

#include <pcg_random.hpp>
#include <xtensor/containers/xtensor.hpp>
#include <xtensor/views/xview.hpp>
#include <xtensor/core/xexpression.hpp>
#include <xtensor/core/xmath.hpp>
#include <xtensor/core/xnoalias.hpp>
#include <xtensor/core/xvectorize.hpp>
#include <xtensor/generators/xbuilder.hpp>
#include <xtensor/core/xiterable.hpp>

#include "Utils.hpp"
#include "Drivers.hpp"
#include "Base64.hpp"


namespace CALevelGen
{
    //This generator is multiple layers of what is officially called "a two-state, radius-1 Moore CA".
    //In other words, each layer is a simple two-state Cellular Automata defined as a lookup table,
    //   mapping current-state to new-state.
    //
    //The current-state is a 9-bit number (the cell itself plus its 8 neighbors, with each cell using 1 bit),
    //   so the lookup table is a 2^9-bit number (512 bits -- mapping each of the 2^9 possible state numbers to an output bit).
    //In hex the table is 128 digits long!
    //
    //The outermost CA layer is very low-resolution, in both space and time, and runs completely independently.
    //The next layer is usually higher-res, and switches between two rules based on the state of the corresponding parent cell
    //   (conceptually, the parent adds 1 new bit to the input state).
    //The third layer is even higher-res, and switches between *four* rules
    //   based on the state of its parent and grandparent cell (conceptually, 2 bits of extra input state).
    //Repeat until reaching the full-resolution innermost layer,
    //   which has N parents and 2^N rulesets to pick from based on all parents' states.
    //
    //This construction allows novel structure to be injected at multiple levels,
    //   potentially producing amazing results.
    //However it also has an unfathomably-large search space!
    //I ran multiple searches to quantify different kinds of 512-bit rulesets, defining a taxonomy for them.
    //But I encourage you to run your own search -- expect totally different kinds of results!
    namespace LayeredMoore
    {
        //A grid state is represented as a 2D tensor of bool.
        //It could be an allocation, view, or expression, so they are generally taken as templated types.

        //Different symmetries/transformations available on a square grid.
        enum class GridPerm
        {
            //NOTE: ordering is important! Other lookup tables are hard-coded with this order.

            None,

            Rot90CW,
            Rot180,
            Rot270CW,

            FlipX,
            FlipY,

            FlipMajorDiag,
            FlipMinorDiag
        };
        constexpr size_t N_GRID_PERMS = 8;
        //All possible symmetries/transformations on a square grid.
        static constexpr auto AllGridPerms = std::to_array({
            GridPerm::None,
            GridPerm::Rot90CW, GridPerm::Rot180, GridPerm::Rot270CW,
            GridPerm::FlipX, GridPerm::FlipY,
            GridPerm::FlipMajorDiag, GridPerm::FlipMinorDiag
        });
        //Lookup table for the inverse of each symmetry/transformation of a square grid.
        static constexpr auto InvertedGridPerms = std::to_array({
            GridPerm::None,
            GridPerm::Rot270CW, GridPerm::Rot180, GridPerm::Rot90CW,
            GridPerm::FlipX, GridPerm::FlipY,
            GridPerm::FlipMajorDiag, GridPerm::FlipMinorDiag
        });
        //GUI names for each permutation, plus an extra null terminator to help Dear ImGUI.
        static constexpr std::array GridPermNames = {
            "None",
            "Rotate 90 CW", "Rotate 180", "Rotate 270 CW",
            "Flip Along X", "Flip Along Y",
            "Flip Along Major Diagonal", "Flip Along Minor Diagonal",
            "\0"
        };
        //Short GUI names for each permutation, plus an extra null terminator to help Dear ImGUI.
        static constexpr std::array GridPermShortNames = {
            "None",
            "Rot90", "Rot180", "Rot270",
            "FlipX", "FlipY",
            "FlipD1", "FlipD2",
            "\0"
        };

        //One 512-bit ruleset definition.
        //Packed tightly into a bitfield, where bit i represents
        //   "output state when surrounding cells are in configuration i".
        //
        //Provides many helpers to work with the per-neighbor bits,
        //   scramble the rule in intuitive ways,
        //   and convert to/from a string.
        struct SingleRule
        {
            static constexpr size_t NBits = (2 * 2 * 2 *
                                             2 * 2 * 2 *
                                             2 * 2 * 2);
            using Bits_t = std::bitset<NBits>;
            using UIndex_t = uint_fast16_t;

            //A small multiline string that visualizes the bit layout of the neighbors:
            //   7 6 5  |
            //   4 8 3  |
            //   2 1 0  v
            static constexpr std::string_view BitLayoutDiagram = "7 6 5  |\n4 8 3  |\n2 1 0  v";


            Bits_t Definition;

            //Default constructor creates a hard-coded ruleset (not necessarily a good one).
            SingleRule() : Definition(0x5abcdef10101010ull) { }
            //RNG constructor fills a ruleset from 64 bits of seed.
            SingleRule(uint64_t seed);
            //Larger-than-Life constructor (for Game of Life pass {0,0,0,1,0,0,0,0,0},{0,0,1,1,0,0,0,0,0}).
            SingleRule(const std::array<bool, 9>& whenToBirth,
                       const std::array<bool, 9>& whenToSurvive);
            //This constructor appends 64-bit words to make a full 512-bit ruleset.
            //They are provided in bitset order (so r1 has the first bits; r8 has the last).
            //Bits are ordered from lsb to msb (so lsb of r1 is the first bit in the set).
            SingleRule(uint64_t r1, uint64_t r2, uint64_t r3, uint64_t r4,
                       uint64_t r5, uint64_t r6, uint64_t r7, uint64_t r8);
            //You can also just provide the bitset directly.
            SingleRule(const Bits_t& bitset) : Definition(bitset) { }

            //Retrieves the correct output state for a cell, given the state of its neighborhood
            //   packed into an integer with 'PackConfigurationIdx()'.
            bool GetOutputState(UIndex_t cellConfigurationIdx) const
            {
                //Only the first 9 bits should be used.
                assert(static_cast<uint64_t>(cellConfigurationIdx) < (uint64_t{ 1 } << 9));

                return Definition[cellConfigurationIdx];
            }

            //When encoding this rule to a string, it always takes up this many chars (of base-64).
            static constexpr size_t StringEncodingSize = CountBase64Digits(NBits / 8);
            //Generates a compact representation of this ruleset that can also be parsed back out.
            void GenerateString(std::vector<char>& outS) const;
            //Tries to parse a rule from the given text.
            //If it succeeds, returns the rule and advances the given string-view
            //   to the next char after this rule.
            //If it fails, returns the error-message.
            static std::variant<SingleRule, std::string> FromString(std::string_view& source);


            //Makes a packed neighborhood state index, given the state of each cell in a neighborhood.
            //Assumes each input is 0 or 1!
            static UIndex_t PackConfigurationIdx(UIndex_t minXY,    UIndex_t midXMinY, UIndex_t maxXMinY,
                                                 UIndex_t minXMidY, UIndex_t midXY,    UIndex_t maxXMidY,
                                                 UIndex_t minXMaxY, UIndex_t midXMaxY, UIndex_t maxXY);
            //Gets the bit index of the neighbor at the given offset from the center cell.
            //Offsets must be -1, 0, or 1!
            static UIndex_t NeighborBitIdx(int xOffset, int yOffset);
            //For each grid permutation, holds a lookup table of the 9 neighbor bits
            //   mapping neighbor bit i to table[i].
            //This can be used to permute a neighbor configuration index
            //   (or more performantly, the ruleset itself).
            //Self state is the highest bit, so the last value in the table is always 8.
            static constexpr std::array<std::array<SingleRule::UIndex_t, 9>, 8> BitPermutationTables = {{
                { 0, 1, 2, 3, 4, 5, 6, 7, 8 },

                { 2, 4, 7, 1, 6, 0, 3, 5, 8 },
                { 7, 6, 5, 4, 3, 2, 1, 0, 8 },
                { 5, 3, 0, 6, 1, 7, 4, 2, 8 },

                { 2, 1, 0, 4, 3, 7, 6, 5, 8 },
                { 5, 6, 7, 3, 4, 0, 1, 2, 8 },

                { 0, 3, 5, 1, 6, 2, 4, 7, 8 },
                { 7, 4, 2, 6, 1, 5, 3, 0, 8 }
            }};
            //Finds the neighbor config index equivalent to the given one but rotated/reflected in some way.
            static UIndex_t PermuteNeighborConfig(UIndex_t c, GridPerm gp);
            
            //Rotates, flips, etc. this rule's behavior.
            SingleRule MakePermuted(GridPerm gp) const;
            //Flips all bits of the rule -- a far more aggressive version of 'MakeInfluenceFlip(8)'.
            SingleRule MakeInverted() const;
            //Flips the given percentage of this rule's bits.
            //Passing coverage >= 1 is equivalent to 'MakeInverted()'.
            SingleRule MakeScrambled(uint64_t seed, float coverage) const;
            //Takes a random subset of rule bits and forces their symmetric counterparts to share values.
            SingleRule MakeSymmetrized(uint64_t seed, float coverage) const;
            //Flips the influence of one neighbor's bit (from 0 to 8, where 8 is the self).
            SingleRule MakeInfluenceFlip(int neighborIdx) const;
        };
        
        //The entire definition of the layered CA.
        struct Generator
        {
            static int ExpectedRuleTreeSize(int nLayers) { return (1 << nLayers) - 1; }
            static constexpr int MaxNLayers = 16; //Because our fast index math type is uint_fast16_t

            int NLayers = 2;
            //The rules are stored from topmost layer on down:
            //  [largest, second-largest-1, second-largest-2, ...]
            //
            //The count is (2^NLayers)-1.
            //The number of banks in layer i is (2^i).
            //The index of the first bank for layer i is (2^i)-1.
            std::vector<SingleRule> RuleTree = { { 0x55aabbcc00110011 }, { 0xfafafafa00110011 }, { 0x1231231231239999 } };
            //The scaling factor from each layer to the next.
            //The count is (NLayers-1).
            //
            //A good default is to use 2 at every level.
            //You may also provide negative values to indicate a *decrease* in detail,
            //   but this is a weird idea that will produce weird results.
            std::vector<int> LayerUpscales = { 2 };
            //The overall density of each layer's initial state (as % of cells living).
            //The count is NLayers.
            std::vector<float> LayerInitialDensities = { 0.3f, 0.4f };
            //Controls the boundary behavior for each layer.
            //The count is NLayers.
            //
            //Null means "wrap", while true/false means a simulated border with that value.
            std::vector<std::optional<bool>> LayerBorders = { false, false };

            //Coarser layers update more slowly.
            //By default there will often be ticks where most/all layers update at once,
            //   causing jarring changes at those timestamps.
            //This flag causes layer updates to be staggered so there's usually no more than 2 layers updating at a time.
            bool StaggerUpdates = true;
            //If false, then each parent layer updates half as frequently as its child no matter what.
            //If true, then each parent's update frequency is related to its child through its upscale factor
            //   (so 2 is half as frequently, 4 is 1/4 as frequently, etc)
            bool TimeScalesFollowPhysicalScales = false;


            //Returns whether this generator is valid.
            bool Validate() const;
            //Fix anything that causes Validate() to return false.
            void Sanitize();

            template<typename I>
            static I GetBankCount(I layerI) { return I{ 1 } << layerI; }
            template<typename I>
            static I GetFirstBankIdx(I layerI) { return (I{ 1 } << layerI) - I{ 1 }; }

            //Gets the minimum resolution recommended so that each layer has meaningful effect.
            glm::ivec2 GetMinRecommendedResolution() const;

            //Compresses a line of parent cell states into an index.
            template<typename I, typename TGetParent>
            static auto PackParentStates(I nParents, TGetParent&& getParent)
            {
                using U = uint_fast16_t;
                assert(nParents <= 16);

                U u = 0;
                for (U parentI = 0; parentI < static_cast<U>(nParents); ++parentI)
                    u += (U{1} << parentI) * U{getParent(parentI)};

                return u;
            }
            //Decides which rule to use for a cell within a particular layer, based on the parent states above that layer.
            template<typename I, typename TGetParent>
            static auto PickRuleTreeIndex(I nParents, TGetParent&& getParent)
            {
                auto offset = PackParentStates(nParents, getParent);
                using U = decltype(offset);

                auto layerI = static_cast<U>(nParents),
                     firstDataI = static_cast<U>((U{1} << layerI) - U{1});
                return firstDataI + offset;
            }
        };

        //The current state of level generation.
        //
        //NOTE that state updates are double-buffered, so
        //   references to grid data should not live past an Update() call.
        struct State
        {
            //The sanitized generator settings (guaranteed to be valid).
            //
            //NOTE: You could technically change small generator parameters during a run and be fine,
            //        but you're not supposed to.
            Generator GeneratorInfo;

            int NTicks = 0;

            std::vector<xt::xtensor<bool, 2>> LayerStates, LayerStatesBuffers;
            std::vector<std::tuple<int, int>> LayerUpdatesSpacingAndOffset;

            //Helpfully maps coordinates of the innermost layer state to coordinates of the various parents.
            //Contains NLayers-1 elements.
            std::vector<std::array<NearestCoordMapper, 2>> LayerParentCoordsBuffer;

            //Constructs a new instance with randomized starting state based on the given seed.
            //
            //If you provide a warning string buffer,
            //   then any problems with the input parameters can be appended to it.
            State(const Generator& generator, int sizeX, int sizeY,
                  uint64_t seed,
                  std::string* outWarning = nullptr);

            //Advances the simulation forward one step.
            //Invalidates any references to the state grids!
            void Update();
        };

        //Base class for different ways of shading the output.
        class ColorScheme
        {
        public:
            //For GUI editing purposes, this base class has some knowledge
            //   of the different possible child classes.
            //It's not ideal, but the classes are all right here in this header so it's no big deal.
            static const char* ChildTypeNamesGuiStrings;

            //Edits the given color scheme, including a widget that lets you swap out the scheme entirely.
            static void FullImGuiEditor(std::unique_ptr<ColorScheme>& target,
                                        bool* didReallocate = nullptr,
                                        bool* didEditExisting = nullptr);

            int NLayers;
            ColorScheme(int nLayers) : NLayers(nLayers) { }

            virtual ~ColorScheme() = default;

            //Child classes should use this to monitor for changes to the sim
            //   that invalidate the current settings.
            virtual void Refresh() {}
            virtual std::unique_ptr<ColorScheme> Clone() const = 0;

            virtual glm::vec3 GetColor(const class Simulator& sim, const glm::ivec3& cellIdx) const = 0;

            //By Dear ImGUI convention, returns whether it was edited.
            virtual bool DoImGuiEditor() = 0;
            //Returns the unique index of this color scheme's type, for the static GUI dropdown.
            //This is tightly coupled to the logic of 'FullImGuiEditor()'.
            virtual int GetImGuiTypeID() const = 0;
        };

        struct SingleRuleTweakerSettings
        {
            //Offer a tab to create brand-new symmetric rules.
            using OuterTotalisticToggles_t = std::array<bool, 9>;
            OuterTotalisticToggles_t OTWhenDead, OTWhenAlive;
            bool UseTotalistic = false;

            //Offer a tab to pick from our ruleset database.
            bool UseDatabase = true;
            int DatabaseFamilyIdx = 0;
            std::vector<float> DatabaseParamValues, DatabaseParamImportances;
            bool ApplyTweaksAfterDatabase = false;

            //Offer a tab to apply tweaks on top of the previous version of this rule.
            bool InvertBits = false;
            GridPerm WholePermutation = GridPerm::None;
            float ScramblePercentage = 0,
                  SymmetrizePercentage = 0;
            std::array<bool, 9> InfluenceFlips = { false, false, false,  false, false, false,  false, false, false };

            void Apply(SingleRule& rule, pcg32& rng) const;
            void RunGUI(int layerI, int bankI, int globalBankI);
        };
        struct SingleLayerTweakerSettings
        {
            //TODO: Rotation settings
            std::vector<SingleRuleTweakerSettings> Bank;

            SingleLayerTweakerSettings() = default;
            SingleLayerTweakerSettings(int layerI)
            {
                for (int i = 0; i < Generator::GetBankCount(layerI); ++i)
                    Bank.emplace_back();
            }

            void Apply(int layerI, Generator& outLayers, pcg32& rng,
                       std::span<SingleRule> outRules) const;
            void RunGUI(int layerI, Generator& outLayers,
                        std::span<SingleRule> outRules);
        };
        //The aspects of rule-tweaking for a whole ruleset, that carry through from one generator to its derivatives.
        struct TweakerSettings
        {
            std::vector<SingleLayerTweakerSettings> PerLayer;
            //Memory of extra layers that were deleted, in order from coarse to fine,
            //   so the user can bring them back unchanged if desired.
            std::vector<SingleLayerTweakerSettings> DeletedLayers;

            TweakerSettings() = default;
            TweakerSettings(int nLayers)
            {
                for (int i = 0; i < nLayers; ++i)
                    PerLayer.emplace_back(i);
            }
        };

        class Tweaker : public Grid3DTweaker
        {
        public:

            TweakerSettings Settings;
            Generator Gen;
            glm::ivec3 Resolution;
            std::unique_ptr<ColorScheme> Coloring;
            
            Tweaker(const TweakerSettings& settings, const Generator& gen,
                    const glm::ivec3& resolution,
                    std::unique_ptr<ColorScheme>&& coloring)
                : Settings(settings), Gen(gen), Resolution(resolution),
                  Coloring(std::move(coloring))
            {
            }
            
            virtual void RunEditor() override;
            virtual std::unique_ptr<Grid3DSimulator> StartNewRun(uint64_t seed) const override;
        };
        class Simulator : public Grid3DSimulator
        {
        public:

            State CaState;
            std::vector<xt::xtensor<bool, 3>> LayerSpacetimeStates;
            TweakerSettings SourceSettings;
            std::unique_ptr<ColorScheme> Coloring;

            //If true, the simulator wraps back around to t=0 after the last time increment.
            //If Finish() is called, this is automatically set to false.
            bool Looping;
            int NextTimeIdx;

            Simulator(const Generator& generator, const glm::ivec3& resolution,
                      uint64_t seed,
                      const ColorScheme* coloring = nullptr,
                      const TweakerSettings* sourceTweaks = nullptr,
                      std::string* outWarning = nullptr);
            virtual glm::vec3 GetColorOfOpaqueCell(const glm::ivec3& idx) const override;
            virtual bool Tick() override;
            virtual bool Finish() override { Looping = false; return Grid3DSimulator::Finish(); }

            virtual const xt::xtensor<bool, 3>& GetGridOpacity() const override
            {
                return LayerSpacetimeStates.back();
            }
            virtual std::unique_ptr<Grid3DTweaker> StartTweaking() const override
            {
                const auto& fullGrid = LayerSpacetimeStates.back();
                return std::make_unique<Tweaker>(
                    SourceSettings,
                    CaState.GeneratorInfo,
                    glm::ivec3{ (int)fullGrid.shape(0), (int)fullGrid.shape(1), (int)fullGrid.shape(2) },
                    Coloring->Clone()
                );
            }

            //TODO: GUI visualize a render of each individual layer.
        };


        class ColorScheme_ByParentStates : public ColorScheme
        {
        public:

            std::vector<glm::vec3> PrecomputedValues;
            uint64_t Seed;

            ColorScheme_ByParentStates(int nLayers, uint64_t seed) : ColorScheme(nLayers), Seed(seed) { Refresh(); }

            virtual void Refresh() override;
            virtual bool DoImGuiEditor() override;
            virtual glm::vec3 GetColor(const Simulator& sim, const glm::ivec3& cellIdx) const override;
            virtual std::unique_ptr<ColorScheme> Clone() const override
            {
                return std::make_unique<ColorScheme_ByParentStates>(
                    NLayers,
                    Seed
                );
            }
            virtual int GetImGuiTypeID() const override { return 0; }
        };
        //TODO: Time-based color scheme
        //TODO: Aggregate color schemes (e.g. 'blend time-based with alpha 0.25 on top of layer-based')

        //TODO: Binary "moore families" file and format
    }
}