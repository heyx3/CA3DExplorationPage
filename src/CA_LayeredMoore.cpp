#include "CA_LayeredMoore.hpp"

#include <glm/glm.hpp>
#include <glm/gtx/color_space.hpp>
#include <xtensor/containers/xtensor.hpp>
#include <xtensor/generators/xbuilder.hpp>
#include <xtensor/core/xmath.hpp>
#include <imgui.h>
#include <imgui-knobs.h>
#include <imgui_internal.h>
#include <ImGuiSugar.hpp>
#include <ImGuiHelpers.hpp>
#include <SDL.h>

#include "Base64.hpp"
#include "Moore2DDatabase/Moore2DDatabase.h"


using namespace CALevelGen;
using namespace CALevelGen::LayeredMoore;


//Here is our neighbor bit-ordering, where 0 is lsb and 8 is msb, Y points downward:
//   7 6 5
//   4 8 3
//   2 1 0

SingleRule::UIndex_t SingleRule::PackConfigurationIdx(
    UIndex_t minXY, UIndex_t midXMinY, UIndex_t maxXMinY,
    UIndex_t minXMidY, UIndex_t midXY, UIndex_t maxXMidY,
    UIndex_t minXMaxY, UIndex_t midXMaxY, UIndex_t maxXY
  )
{
    return (minXY    << UIndex_t{ 7 }) | (midXMinY << UIndex_t{ 6 }) | (maxXMinY << UIndex_t{ 5 }) |
           (minXMidY << UIndex_t{ 4 }) | (midXY    << UIndex_t{ 8 }) | (maxXMidY << UIndex_t{ 3 }) |
           (minXMaxY << UIndex_t{ 2 }) | (midXMaxY << UIndex_t{ 1 }) | (maxXY    << UIndex_t{ 0 });
 }
SingleRule::UIndex_t SingleRule::NeighborBitIdx(int xOffset, int yOffset)
{
    assert(xOffset >= -1 && xOffset <= 1);
    assert(yOffset >= -1 && yOffset <= 1);
    int xI = xOffset + 1,
        yI = yOffset + 1;

    return std::array{
        7, 6, 5,
        4, 8, 3,
        2, 1, 0
    }[xI + (3 * yI)];
}

SingleRule::SingleRule(uint64_t seed)
{
    auto rng = SeedRng(seed, 0xa1b1c02d300e40f5);
    for (uint64_t wordI = 0; wordI < 8; ++wordI)
    {
        //Annoyingly, evaluation order of multiple 'rng()' in one expressoion is not guaranteed.
        auto wordA = rng(),
             wordB = rng();
        uint64_t word = (static_cast<uint64_t>(wordA) << uint64_t{ 32 }) |
                         static_cast<uint64_t>(wordB);

        uint64_t bitOffset = wordI * 64;
        for (uint64_t bitI = 0; bitI < 64; ++bitI)
            Definition[bitI + bitOffset] = (word >> bitI) & 0b1;
    }
}
SingleRule::SingleRule(const std::array<bool, 9>& whenToBirth,
                       const std::array<bool, 9>& whenToSurvive)
{
    for (UIndex_t neighborConfig = 0; neighborConfig < NBits; ++neighborConfig)
    {
        auto nLiveNeighbors = std::popcount(static_cast<uint32_t>(neighborConfig) & 0b011111111u);
        bool isSelfAlive = (neighborConfig & 0b100000000) != 0;

        bool selfEndsUpAlive = (isSelfAlive && whenToSurvive[nLiveNeighbors]) ||
                               (!isSelfAlive && whenToBirth[nLiveNeighbors]);
        Definition[neighborConfig] = selfEndsUpAlive;
    }
}
SingleRule::SingleRule(uint64_t r1, uint64_t r2, uint64_t r3, uint64_t r4,
                       uint64_t r5, uint64_t r6, uint64_t r7, uint64_t r8)
{
    auto insert = [&](UIndex_t wordI, uint64_t word)
    {
        uint64_t bitOffset = wordI * 64;
        for (uint64_t bitI = 0; bitI < 64; ++bitI)
            Definition[bitOffset + bitI] = (word >> bitI) & 0b1;
    };
    insert(0, r1);
    insert(1, r2);
    insert(2, r3);
    insert(3, r4);
    insert(4, r5);
    insert(5, r6);
    insert(6, r7);
    insert(7, r8);
}

SingleRule::UIndex_t SingleRule::PermuteNeighborConfig(UIndex_t cIn, GridPerm gp)
{
    auto permuteTable = BitPermutationTables[static_cast<int>(gp)];

    UIndex_t cOut = 0;
    for (UIndex_t nI = 0; nI < 9; ++nI)
    {
        UIndex_t sourceBit = (cIn >> nI) & UIndex_t{1};
        cOut |= sourceBit << permuteTable[nI];
    }
    return cOut;
}
SingleRule SingleRule::MakePermuted(GridPerm gp) const
{
    SingleRule out;
    for (UIndex_t sourceConfig = 0; sourceConfig < NBits; ++sourceConfig)
        out.Definition[PermuteNeighborConfig(sourceConfig, gp)] = Definition[sourceConfig];
    return out;
}
SingleRule SingleRule::MakeInverted() const
{
    return { ~Definition };
}
SingleRule SingleRule::MakeScrambled(uint64_t seed, float coverage) const
{
    auto rng = SeedRng(seed, 0xaa848484392f0);

    UIndex_t nChoices = std::clamp(
        static_cast<UIndex_t>((NBits * coverage) + Rng32Float01(rng)),
        UIndex_t{0},
        static_cast<UIndex_t>(NBits)
    );
    if (nChoices == NBits)
        return MakeInverted();
    if (nChoices < 1)
        return *this;

    SingleRule out = *this;
    ForRandomSubset(static_cast<UIndex_t>(NBits), nChoices, rng,
                    [&](UIndex_t c) { out.Definition.flip(c); });
    return out;
}
SingleRule SingleRule::MakeSymmetrized(uint64_t seed, float coverage) const
{
    if (coverage <= 0)
        return *this;

    auto rng = SeedRng(seed, 0xaa8400f);

    //Many configurations are symmetrical in some way, which means
    //   you can't neatly divide the 512 configurations by the 8 permutations of a square.
    //This makes it hard to precisely symmetrize X% of configurations
    //   like how we precisely scramble them above.
    //Instead, we'll approximate the coverage.
    Bits_t handledAlready;
    SingleRule out = *this;
    for (UIndex_t c = 0; c < NBits; ++c)
    {
        if (handledAlready[c])
            continue;

        std::array<UIndex_t, N_GRID_PERMS> allCs;
        for (int gp = 0; gp < N_GRID_PERMS; ++gp)
        {
            allCs[gp] = PermuteNeighborConfig(c, AllGridPerms[gp]);
            handledAlready[allCs[gp]] = true;
        }

        if (Rng32Float01(rng) < coverage)
        {
            //One option is to take the "majority vote" for this bit -- median of the bits across the <=8 permutations.
            //Another is to pick a random choice from among the permutations.
            //The latter has a much softer effect and we'll use it for now.
            bool newValue = Definition[allCs[pcg_extras::bounded_rand(rng, N_GRID_PERMS)]];
            for (UIndex_t c2 : allCs)
                out.Definition[c2] = newValue;
        }
    }

    return out;
}
SingleRule SingleRule::MakeInfluenceFlip(int _cellIdx) const
{
    assert(_cellIdx >= 0 && _cellIdx < 9);
    auto cellIdx = static_cast<UIndex_t>(_cellIdx);

    //For each config, swap it with the one where the given neighbor is flipped.
    Bits_t flippedAlready;
    SingleRule out;
    for (UIndex_t c = 0; c < NBits; ++c)
    {
        if (flippedAlready[c])
            continue;
        
        UIndex_t cFlip = c ^ (UIndex_t{1} << cellIdx);
        flippedAlready[c] = true;
        flippedAlready[cFlip] = true;

        out.Definition[c] = Definition[cFlip];
        out.Definition[cFlip] = Definition[c];
    }
    return out;
}

void SingleRule::GenerateString(std::vector<char>& outS) const
{
    //Copy the bits out into encodable words.
    std::array<uint64_t, NBits / 64> bitWords;
    for (size_t wordI = 0; wordI < NBits / 64; ++wordI)
    {
        uint64_t nextWord = 0;
        for (uint64_t bitI = 0; bitI < 64; ++bitI)
            nextWord |= static_cast<uint64_t>(Definition[bitI + (wordI * 64)]) << bitI;

        bitWords[wordI] = nextWord;
    }

    EncodeBase64(bitWords, outS);
}
std::variant<SingleRule, std::string> SingleRule::FromString(std::string_view& source)
{
    if (source.size() < StringEncodingSize)
        return "Not enough characters for a rule bank";

    std::array<uint64_t, NBits / 64> bitWords;
    if (!DecodeBase64(source.substr(0, StringEncodingSize), bitWords))
        return "Not valid base64";
    source = source.substr(StringEncodingSize);

    return SingleRule{
        bitWords[0], bitWords[1], bitWords[2], bitWords[3],
        bitWords[4], bitWords[5], bitWords[6], bitWords[7]
    };
}

//Temperance House, Feb 19

bool Generator::Validate() const
{
    return NLayers > 0 && NLayers <= MaxNLayers &&
           (RuleTree.size() == ExpectedRuleTreeSize(NLayers)) &&
           (LayerUpscales.size() == NLayers - 1) &&
           (LayerInitialDensities.size() == NLayers) &&
           //All upscale values are nonzero (negatives mean downscale)
           std::accumulate(LayerUpscales.begin(), LayerUpscales.end(),
                           true, [](bool b, int i) { return b && (i != 0); }) &&
           (LayerBorders.size() == NLayers);
}
void Generator::Sanitize()
{
    NLayers = std::clamp(NLayers, 1, MaxNLayers);

    for (auto i = RuleTree.size(); i < ExpectedRuleTreeSize(NLayers); ++i)
        RuleTree.emplace_back(0x0000efabcdef0123 * i);
    RuleTree.erase(RuleTree.begin() + ExpectedRuleTreeSize(NLayers), RuleTree.end());

    for (auto i = LayerUpscales.size(); i < NLayers - 1; ++i)
        LayerUpscales.push_back(2);
    LayerUpscales.erase(LayerUpscales.begin() + (NLayers - 1), LayerUpscales.end());
    for (int& scale : LayerUpscales)
        if (scale == 0)
            scale = 1;

    for (auto i = LayerInitialDensities.size(); i < NLayers; ++i)
        LayerInitialDensities.push_back(0.3f);
    LayerInitialDensities.erase(LayerInitialDensities.begin() + NLayers, LayerInitialDensities.end());
    for (float& d : LayerInitialDensities)
        d = std::clamp(d, 0.0f, 1.0f);

    for (auto i = LayerBorders.size(); i < NLayers; ++i)
        LayerBorders.emplace_back(false);
    LayerBorders.erase(LayerBorders.begin() + NLayers, LayerBorders.end());
}

glm::ivec2 Generator::GetMinRecommendedResolution() const
{
    glm::ivec2 r{ 3, 3 };
    for (int layerI = 1; layerI < NLayers; ++layerI)
    {
        if (LayerUpscales[layerI - 1] > 0)
            r *= LayerUpscales[layerI - 1];
        else if (LayerUpscales[layerI - 1] < 0)
            r = glm::max(glm::ivec2{ 3, 3 }, r / -LayerUpscales[layerI - 1]);
            //TODO: Inflate the returned r based on how hard we hit the 3x3 clamp, so that clamping was never necessary
        //LayerUpscales could sometimes be 0 during GUI editing; in this case just pretend it didn't happen.
    }
    return r;
}

State::State(const Generator& generator, int sizeX, int sizeY,
             uint64_t seed,
             std::string* outWarning)
    : GeneratorInfo(generator)
{
    //Validate and fix inputs.
    if (!GeneratorInfo.Validate())
    {
        if (outWarning)
            *outWarning += std::string("Generator settings are invalid and will be tweaked!\n");
        GeneratorInfo.Sanitize();
    }
    if (std::min(sizeX, sizeY) < 1)
    {
        if (outWarning)
            *outWarning += std::string("Grid size was <= 0! Bumping it up to at least 1x1\n");
        sizeX = std::max(sizeX, 1);
        sizeY = std::max(sizeY, 1);
    }

    //Set up the initialization of each layer.
    auto pickPixel = [&](int layerI, size_t posX, size_t posY) -> bool
    {
        auto rng = SeedRng(posX, posY, layerI, seed);
        return (Rng32Float01(rng) < GeneratorInfo.LayerInitialDensities[layerI]);
    };

    //The size is defined in terms of the last/most detailed layer, so
    //   generate the layer states from most-detailed to least,
    //   then reverse the list to order it like the other layer data.
    int layerSizeX = sizeX,
        layerSizeY = sizeY;
    bool warnedAboutLayerSize = false;
    for (int layerI = GeneratorInfo.NLayers - 1; layerI >= 0; --layerI)
    {
        //Generate the grid.
        LayerStates.push_back(std::apply(
            xt::vectorize([&](size_t x, size_t y) { return pickPixel(layerI, x, y); }),
            xt::meshgrid(
                xt::arange<size_t>(layerSizeX),
                xt::arange<size_t>(layerSizeY)
            )
        ));

        //Downscale for the next layer.
        if (layerI > 0)
        {
            int downscale = GeneratorInfo.LayerUpscales[static_cast<size_t>(layerI - 1)];
            if (downscale > 0)
            {
                layerSizeX /= downscale;
                layerSizeY /= downscale;
            }
            else
            {
                layerSizeX *= -downscale;
                layerSizeY *= -downscale;
            }
            if (std::min(layerSizeX, layerSizeY) < 1)
            {
                if (!warnedAboutLayerSize && outWarning)
                {
                    *outWarning += std::string(
                        "A layer was downscaled to size 0! "
                          "It and all subsequent layers will be inflated to at least 1x1, "
                          "but results may be poor.\n"
                    );
                    warnedAboutLayerSize = true;
                }

                layerSizeX = std::max(layerSizeX, 1);
                layerSizeY = std::max(layerSizeY, 1);
            }

            LayerParentCoordsBuffer.push_back(std::to_array({
                NearestCoordMapper{ uint32_t(sizeX), uint32_t(layerSizeX) },
                NearestCoordMapper{ uint32_t(sizeY), uint32_t(layerSizeY) }
            }));
        }
    }
    std::reverse(LayerStates.begin(), LayerStates.end());
    std::reverse(LayerParentCoordsBuffer.begin(), LayerParentCoordsBuffer.end());

    //Set up tick buffers.
    LayerStatesBuffers = LayerStates;

    //Cache the update behavior at each layer.
    LayerUpdatesSpacingAndOffset.resize(GeneratorInfo.NLayers);
    int updateScale = 1;
    for (int layerI = GeneratorInfo.NLayers - 1; layerI >= 0; --layerI)
    {
        /*
            Sample update regimen with physical scaling AND staggering:
                last layer:    0,    ,  scale 1, offset 0
                last-1 layer:  1,  *2,  scale 2, offset 1
                last-2 layer:  2,  *2,  scale 4, offset 2
                last-3 layer:  3,  *1,  scale 4, offset 3
                last-4 layer:  4,  *4,  scale 8, offset 4
            Ticks:
                0: {1, 0, 0, 0, 0 } = 1/5
                1: {1, 1, 0, 0, 0 } = 2/5
                2: {1, 0, 1, 0, 0 } = 2/5
                3: {1, 1, 0, 1, 0 } = 3/5
                4: {1, 0, 0, 0, 1 } = 2/5
                5: {1, 1, 0, 0, 0 } = 2/5
                6: {1, 0, 1, 0, 0 } = 2/5
                7: {1, 1, 0, 1, 0 } = 3/5
                8: {1, 0, 0, 0, 0 } = 1/5
                9: {1, 1, 0, 0, 0 } = 2/5
                10: {1, 0, 1, 0, 0 } = 2/5
                11: {1, 1, 0, 1, 0 } = 2/5
                12: {1, 0, 0, 0, 1 } = 2/5
                13: {1, 1, 0, 0, 0 } = 2/5
            Honestly not sure why it works so well, even though I wrote it...can it be improved?
            I think all layers with the same scale N should evenly distribute themselves across the offset range of 0 to N-1;
                on the other hand it's expected that scale factors are nearly always >1.
        */

        LayerUpdatesSpacingAndOffset[layerI] = std::make_tuple(
            updateScale,
            GeneratorInfo.StaggerUpdates ? ((GeneratorInfo.NLayers - 1 - layerI) % updateScale) : 0
        );
        if (layerI > 0)
        {
            if (GeneratorInfo.TimeScalesFollowPhysicalScales)
            {
                int physicalScale = GeneratorInfo.LayerUpscales[layerI - 1];
                if (physicalScale > 0)
                    updateScale *= physicalScale;
                else
                    updateScale = std::max(1, updateScale / -physicalScale);
            }
            else
            {
                updateScale *= 2;
            }
        }
    }
}

void State::Update()
{
    //Process the higher layers first since they dictate the lower layers.
    for (int layerI = 0; layerI < GeneratorInfo.NLayers; ++layerI)
    {
        auto [layerTickSpacing, layerTickOffset] = LayerUpdatesSpacingAndOffset[layerI];
        if (NTicks % layerTickSpacing == layerTickOffset)
        {
            std::array targetSize{
                LayerStates[layerI].shape()[0],
                LayerStates[layerI].shape()[1]
            };

            //Precompute the mapping from child pixel to each parent layer's pixels.
            int nParents = layerI;
            LayerParentCoordsBuffer.clear();
            for (int parentI = 0; parentI < nParents; ++parentI)
            {
                LayerParentCoordsBuffer.push_back({
                    NearestCoordMapper{
                        static_cast<uint32_t>(targetSize[0]),
                        static_cast<uint32_t>(LayerStates[parentI].shape()[0])
                    },
                    NearestCoordMapper{
                        static_cast<uint32_t>(targetSize[1]),
                        static_cast<uint32_t>(LayerStates[parentI].shape()[1])
                    }
                });
            }
            //Note that after the last layer is computed, LayerParentCoordsBuffer contains
            //   the mapping promised in its doc-comment.

            //Apply the rule at each cell.
            //The boundary behavior is chosen at compile-time to keep it out of the hot loop.
            auto makeNewStateGenerator = [&]<bool Wraps>(std::bool_constant<Wraps>, bool borderIfNotWrapped)
            {
                return [&, borderIfNotWrapped](size_t x, size_t y) -> bool
                {
                    auto ruleIdx = GeneratorInfo.PickRuleTreeIndex(
                        nParents,
                        [&](size_t parentI)
                        {
                            auto x2 = LayerParentCoordsBuffer[parentI][0](static_cast<uint32_t>(x)),
                                 y2 = LayerParentCoordsBuffer[parentI][1](static_cast<uint32_t>(y));
                            return LayerStates[parentI](x2, y2);
                        }
                    );
                    const SingleRule& rule = GeneratorInfo.RuleTree[ruleIdx];

                    const auto& grid = LayerStates[layerI];
                    int sizeX = static_cast<int>(targetSize[0]),
                        sizeY = static_cast<int>(targetSize[1]);

                    using U = SingleRule::UIndex_t;
                    auto getBit = [&](int dX, int dY) -> U
                    {
                        int nX = static_cast<int>(x) + dX,
                            nY = static_cast<int>(y) + dY;

                        if constexpr (Wraps)
                        {
                            nX += (nX < 0) ? sizeX : ((nX >= sizeX) ? -sizeX : 0);
                            nY += (nY < 0) ? sizeY : ((nY >= sizeY) ? -sizeY : 0);
                            return grid(nX, nY);
                        }
                        else
                        {
                            bool inBounds = (nX >= 0) && (nY >= 0) && (nX < sizeX) && (nY < sizeY);
                            return inBounds ? grid(nX, nY) : borderIfNotWrapped;
                        }
                    };
                    return rule.GetOutputState(SingleRule::PackConfigurationIdx(
                        getBit(-1, -1), getBit(0, -1), getBit(1, -1),
                        getBit(-1, 0),  getBit(0, 0),  getBit(1, 0),
                        getBit(-1, 1),  getBit(0, 1),  getBit(1, 1)
                    ));
                };
            };
            auto cellIdcs = xt::meshgrid(
                xt::arange<size_t>(targetSize[0]),
                xt::arange<size_t>(targetSize[1])
            );
            if (const auto& border = GeneratorInfo.LayerBorders[layerI]; border.has_value())
                xt::noalias(LayerStatesBuffers[layerI]) = std::apply(xt::vectorize(makeNewStateGenerator(std::false_type{}, *border)), cellIdcs);
            else
                xt::noalias(LayerStatesBuffers[layerI]) = std::apply(xt::vectorize(makeNewStateGenerator(std::true_type{}, false)), cellIdcs);

            //Immediately apply this state so that subsequent layers can see it.
            std::swap(LayerStates[layerI], LayerStatesBuffers[layerI]);
        }
    }

    NTicks += 1;
}

const char* ColorScheme::ChildTypeNamesGuiStrings = "ColorByParentLayers\0";
void ColorScheme::FullImGuiEditor(std::unique_ptr<ColorScheme>& target,
                                  bool* didReallocate, bool* didEditExisting)
{
    assert(target.get());

    //For simplicity make sure the flag handles are never null.
    bool dummyReallocate = false,
         dummyEditExisting = false;
    if (!didReallocate)
        didReallocate = &dummyReallocate;
    if (!didEditExisting)
        didEditExisting = &dummyEditExisting;

    //Edit the color scheme's type.
    int currentType = target->GetImGuiTypeID();
    int newType = currentType;
    ImGui::SetNextItemWidth(150.0f);
    *didReallocate = ImGui::Combo("Scheme", &newType, ChildTypeNamesGuiStrings, 1);
    auto& guiRng = ThreadLocalRng();
    if (newType != currentType)
    {
        switch (newType)
        {
            case 0: target = std::make_unique<ColorScheme_ByParentStates>(target->NLayers, guiRng()); break;
            default: assert(false);
        }
    }

    //Edit the scheme itself.
    *didEditExisting = target->DoImGuiEditor();
}

void SingleRuleTweakerSettings::RunGUI(int layerI, int bankI, int globalBankI)
{
    ImGui::PushID(globalBankI);

    IMGUI_with_TabBar("Mode", ImGuiTabBarFlags_DrawSelectedOverline |
                                ImGuiTabBarFlags_FittingPolicyScroll)
    {
        ImGuiTabItemFlags tabItemFlags = ImGuiTabItemFlags_NoReorder;

        IMGUI_with_TabItem("Search", nullptr, tabItemFlags)
        {
            ImGui::SetItemTooltip("Find a ruleset based on the behavior you want it to have.\n"
                                    "This is the recommended way to pick a rule!");

            using namespace Moore2DDatabase;

            //Select the rule family.
                UseDatabase = true;
                ImGui::Dummy({ 20, 0 });
                ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            IMGUI_with_Combo("Family", RuleFamilies[DatabaseFamilyIdx].Name)
            {
                for (int iF = 0; iF < NRuleFamilies; ++iF)
                {
                    bool selected = (iF == DatabaseFamilyIdx);
                    if (ImGui::Selectable(RuleFamilies[iF].Name, &selected))
                        DatabaseFamilyIdx = iF;

                    if (selected)
                        ImGui::SetItemDefaultFocus();
                    ImGui::SetItemTooltipWrapped("%s", RuleFamilies[iF].Tooltip);
                }
            }
            ImGui::SetItemTooltip("%s\n\n%s -- %s",
                                  "The general kind of rule to use--\nmore precise parameters can be chosen below.",
                                  RuleFamilies[DatabaseFamilyIdx].Name,
                                  RuleFamilies[DatabaseFamilyIdx].Tooltip);
            ImGui::Dummy({ 0, 10 });

            //Specify ideal values and importances for each parameter.
            const auto& family = RuleFamilies[DatabaseFamilyIdx];
            for (size_t paramI = 0; paramI < family.NParameters; ++paramI)
            {
                //Make sure an entry exists to be edited.
                while (DatabaseParamValues.size() <= paramI)
                {
                    DatabaseParamValues.push_back(0.5f);
                    DatabaseParamImportances.push_back(0.0f);
                }

                //Add separators, and a line break every other param.
                if (paramI % 2 == 1)
                {
                    ImGui::SameLine(0, 10);
                    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 1.0f);
                    ImGui::SameLine(0, 10);
                }
                else if (paramI > 0)
                {
                    ImGui::SameLine(0, 10);
                    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 3.0f);
                }
                IMGUI_with_ItemWidth(100)
                    IMGUI_with_ID(family.Parameters[paramI].Name)
                    IMGUI_with_Group
                {
                    ImGui::TextCentered(family.Parameters[paramI].Name);

                    IMGUI_with_Disabled(DatabaseParamImportances[paramI] <= 0)
                    {
                        ImGui::SliderFloat(
                            "Target    ", &DatabaseParamValues[paramI], 0, 1,
                            //Parameter values are only accurate to 1/256; 3 decimals is excessive
                            "%.2f",
                            ImGuiSliderFlags_AlwaysClamp
                        );
                    }

                    ImGui::SliderFloat("Importance", &DatabaseParamImportances[paramI], 0, 1,
                                       "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    ImGui::SetItemTooltip("How close the final rule must be to this parameter value.\n"
                                            "0 means 'doesn't matter at all'");
                }
                ImGui::SetItemTooltipWrapped("%s", family.Parameters[paramI].Tooltip);
            }
            ImGui::SameLine(0, 10);
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 3.0f);

            //Remove extraneous parameter storage.
            DatabaseParamValues.erase(DatabaseParamValues.begin() + family.NParameters,
                                      DatabaseParamValues.end());
            DatabaseParamImportances.erase(DatabaseParamImportances.begin() + family.NParameters,
                                           DatabaseParamImportances.end());

            ImGui::Dummy({ 20, 0 });
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100);
            ImGui::Checkbox("Also use tweaks", &ApplyTweaksAfterDatabase);
            ImGui::SetItemTooltip("If true, the 'Tweaks' tab is applied\n  right after finding a rule.");
        }
        else
        {
            UseDatabase = false;
        }

        IMGUI_with_TabItem("Tweak", nullptr, tabItemFlags)
        {
            ImGui::SetItemTooltip("Apply some modifications to the original copy of this rule");

            IMGUI_with_Group
            {
                ImGui::TextAligned(0.5f, 50.0f, "%i", bankI + 1);

                IMGUI_with_Group
                {
                    ImGui::Dummy({ 0, 20 });
                    ImGui::Checkbox("~", &InvertBits);
                }
                ImGui::SetItemTooltip("Inverts the entire ruleset -- a drastic operation!");

                ImGui::SameLine(0, 10);
                IMGUI_with_Group
                {
                    #define CFI_GUI(name, xOff, yOff) \
                        ImGui::Checkbox("##" #name, &InfluenceFlips[SingleRule::NeighborBitIdx(xOff, yOff)])

                    CFI_GUI(MinXY, -1, -1);   ImGui::SameLine(0, 5);
                    CFI_GUI(MidXMinY, 0, -1); ImGui::SameLine(0, 5);
                    CFI_GUI(MaxXMinY, 1, -1); ImGui::SameLine(0, 5);
                    ImGui::Text("|");

                    CFI_GUI(MinXMidY, -1, 0); ImGui::SameLine(0, 5);
                    CFI_GUI(MidXY, 0, 0);     ImGui::SameLine(0, 5);
                    CFI_GUI(MaxXMidY, 1, 0);  ImGui::SameLine(0, 5);
                    ImGui::Text("|");

                    CFI_GUI(MinXMaxY, -1, 1); ImGui::SameLine(0, 5);
                    CFI_GUI(MidXMaxY, 0, 1);  ImGui::SameLine(0, 5);
                    CFI_GUI(MaxXY, 1, 1);     ImGui::SameLine(0, 5);
                    ImGui::Text("V");

                    #undef CFI_GUI
                }
                ImGui::SetItemTooltip("Reverses the input of particular neighbor cells");

                ImGui::SameLine(0, 10);
                IMGUI_with_Group
                {
                    ImGui::Dummy({ 0, 20 });
                    auto chosenPerm = std::to_underlying(WholePermutation);
                    ImGui::SetNextItemWidth(80.0f);
                    if (ImGui::Combo("##GridPermutation", &chosenPerm, GridPermShortNames.data(), GridPermShortNames.size()))
                        WholePermutation = static_cast<GridPerm>(chosenPerm);
                }
                ImGui::SetItemTooltip("Rotates/reflects the entire ruleset,\nequivalent to rotating/reflecting the grid it operates on");

                ImGui::Dummy({ 20, 0 });
                ImGui::SameLine();
                float scramblePercent = ScramblePercentage * 100;
                if (ImGuiKnobs::Knob("Scramble", &scramblePercent, 0, 100,
                                        0, "%.1f%%", ImGuiKnobVariant_Dot, 0,
                                        ImGuiKnobFlags_AlwaysClamp,
                                        100, -1.0f, -1.0f))
                {
                    ScramblePercentage = scramblePercent / 100;
                }
                ImGui::SetItemTooltip("Flips some percentage of rule bits. Flipping 100%% is equivalent to toggling '~'");
                ImGui::SameLine(0, 10);
                float symmetrizePercent = SymmetrizePercentage * 100;
                if (ImGuiKnobs::Knob("Symmetrize", &symmetrizePercent, 0, 100,
                                        0, "%.1f%%", ImGuiKnobVariant_Dot, 0,
                                        ImGuiKnobFlags_AlwaysClamp,
                                        100, -1.0f, -1.0f))
                {
                    SymmetrizePercentage = symmetrizePercent / 100;
                }
                ImGui::SetItemTooltip("Fixes a random fraction of the ruleset to be symmetrical");
            }
        }

        IMGUI_with_TabItem("Totalistic", nullptr, tabItemFlags)
        {
            ImGui::SetItemTooltip("Define a simple symmetric rule, like Game of Life");

            UseTotalistic = true;
            constexpr const char* tooltipDead = "When a cell is dead, this table controls rebirth\n"
                                                  "  based on the 0-8 alive neighbors around it.\n"
                                                  "For Game of Life, check 3 and uncheck the rest";
            constexpr const char* tooltipAlive = "When a cell is alive, this table controls survival\n"
                                                   "  based on the 0-8 alive neighbors around it.\n"
                                                   "For Game of Life, check 2 and 3 and uncheck the rest";
            ImGuiTableFlags tableFlags = ImGuiTableFlags_SizingFixedSame |
                                           ImGuiTableFlags_NoHostExtendX;
                
            IMGUI_with_Group
            {
                ImGui::Dummy({ 0, 20 });
                ImGui::Text("0");
                ImGui::Checkbox("##D_Checkbox0", &OTWhenDead[0]);
            }
            ImGui::SetItemTooltip(tooltipDead);

            ImGui::SameLine();

            IMGUI_with_Table("Dead", 4, tableFlags)
            {
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%i", i+1);
                }
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    static const char* options[] = {
                        "##D_Checkbox1",
                        "##D_Checkbox2",
                        "##D_Checkbox3",
                        "##D_Checkbox4"
                    };
                    ImGui::Checkbox(options[i], &OTWhenDead[i + 1]);
                }

                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    static const char* options[] = {
                        "##D_Checkbox5",
                        "##D_Checkbox6",
                        "##D_Checkbox7",
                        "##D_Checkbox8"
                    };
                    ImGui::Checkbox(options[i], &OTWhenDead[i + 5]);
                }
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%i", i + 5);
                }
            }
            ImGui::SetItemTooltip(tooltipDead);


            IMGUI_with_Table("Alive", 4, tableFlags)
            {
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%i", i+1);
                }
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    static const char* options[] = {
                        "##A_Checkbox1",
                        "##A_Checkbox2",
                        "##A_Checkbox3",
                        "##A_Checkbox4"
                    };
                    ImGui::Checkbox(options[i], &OTWhenAlive[i + 1]);
                }

                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    static const char* options[] = {
                        "##A_Checkbox5",
                        "##A_Checkbox6",
                        "##A_Checkbox7",
                        "##A_Checkbox8"
                    };
                    ImGui::Checkbox(options[i], &OTWhenAlive[i + 5]);
                }
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%i", i + 5);
                }
            }
            ImGui::SetItemTooltip(tooltipAlive);

            ImGui::SameLine();

            IMGUI_with_Group
            {
                ImGui::Dummy({ 0, 20 });
                ImGui::Text("0");
                ImGui::Checkbox("##A_Checkbox0", &OTWhenAlive[0]);
            }
            ImGui::SetItemTooltip(tooltipAlive);
        }
        else
        {
            UseTotalistic = false;
        }

        //TODO: Raw entry
    }

    ImGui::PopID();
}
void SingleRuleTweakerSettings::Apply(SingleRule& rule, pcg32& rng) const
{
    if (UseTotalistic)
    {
        rule = { OTWhenDead, OTWhenAlive };
    }
    else if (UseDatabase)
    {
        //TODO: Temperature param
        int databaseIdx = Moore2DDatabase::FindBestRule(DatabaseFamilyIdx,
                                                        DatabaseParamValues, DatabaseParamImportances,
                                                        ThreadLocalRng()(),
                                                        1,
                                                        //TODO: Track and display the error amount in the GUI
                                                        nullptr);
        auto entry = Moore2DDatabase::GetRuleBank(databaseIdx);
        rule = { entry.Bits };
    }

    if (!UseTotalistic && (!UseDatabase || ApplyTweaksAfterDatabase))
    {
        for (int neighborI = 0; neighborI < 9; ++neighborI)
            if (InfluenceFlips[neighborI])
                rule = rule.MakeInfluenceFlip(neighborI);
        if (InvertBits)
            rule = rule.MakeInverted();
        rule = rule.MakePermuted(WholePermutation);

        rule = rule.MakeScrambled(rng(), ScramblePercentage);
        rule = rule.MakeSymmetrized(rng(), SymmetrizePercentage);
    }
}

void SingleLayerTweakerSettings::RunGUI(int layerI, Generator& outLayers,
                                        std::span<SingleRule> outRules)
{
    ImGui::PushID(layerI);

    IMGUI_with_Group
    {
        auto& borderSetting = outLayers.LayerBorders[layerI];
        int borderEnum = borderSetting.has_value() ? (*borderSetting ? 2 : 1) : 0;
        ImGui::Dummy({ 0.0f, 20.0f + (layerI == 0 ? 15 : 0) });
        ImGui::SetNextItemWidth(60.0f);
        if (ImGui::Combo("Border", &borderEnum, "Wrap\0False\0True\0", 3))
        {
            switch (borderEnum)
            {
                case 0: borderSetting.reset(); break;
                case 1: borderSetting = false; break;
                case 2: borderSetting = true; break;
                default: assert(false); break;
            }
        }
        ImGui::SetItemTooltip("The boundary behavior -- constant false, constant true, or wrapped");

        if (layerI > 0)
        {
            auto& upscale = outLayers.LayerUpscales[layerI - 1];
            ImGui::SetNextItemWidth(60.0f);
            ImGui::DragInt("Scale", &upscale);
            if (ImGui::IsItemDeactivatedAfterEdit() && upscale == 0)
                upscale = 2;
            ImGui::SetItemTooltip(
                "Scale of this layer's resolution compared to its coarser parent.\n"
                  "You can use negative values to make this layer *more* coarse than its parent.\n"
                  "Strongly recommend using 2 in most cases"
            );
        }
    }

    ImGui::SameLine(0, 20);

    float densityPct = outLayers.LayerInitialDensities[layerI] * 100;
    if (ImGuiKnobs::Knob("Initial Density", &densityPct, 0, 100,
                         0, "%.1f%%", ImGuiKnobVariant_Dot,
                         0, ImGuiKnobFlags_AlwaysClamp,
                         100, -1.0f, -1.0f))
    {
        outLayers.LayerInitialDensities[layerI] = densityPct / 100;
    }

    //On a new line, edit each rule bank for this layer.
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Horizontal, 1.0f);
    int firstBankI = outLayers.GetFirstBankIdx(layerI);
    for (int bankI = 0; bankI < outLayers.GetBankCount(layerI); ++bankI)
    {
        if (bankI > 0)
        {
            ImGui::SameLine(0, 15);
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 8.0f);
            ImGui::SameLine(0, 15);
        }
        
        //Nest the bank in its own group/dynamically-sized child window.
        IMGUI_with_ID(bankI)
        {
            IMGUI_with_Child("Bank", ImVec2{ 0, 0 },
                             ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY)
            {
                Bank[bankI].RunGUI(layerI, bankI, bankI + outLayers.GetFirstBankIdx(layerI));
            }
        }
    }

    ImGui::PopID();
}
void SingleLayerTweakerSettings::Apply(int layerI, Generator& outLayers,
                                       pcg32& rng,
                                       std::span<SingleRule> outRules) const
{
    for (int bankI = 0; bankI < outRules.size(); ++bankI)
        Bank[bankI].Apply(outRules[bankI], rng);
}

void Tweaker::RunEditor()
{
    //Edit resolution.
    //Let the user know if they're picking one that's too low.
    //Prevent them from picking one that's too high.
    auto minRes2D = Gen.GetMinRecommendedResolution();
    uint64_t maxCellCount = uint64_t{ 1024 } * 1024 * uint64_t{ 512 };
    bool resIsSmall = (Resolution.x < minRes2D.x || Resolution.y < minRes2D.y);
    if (resIsSmall)
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{ 1.0f, 0.5f, 0.5f, 1.0f });
    ImGui::DragInt3("Resolution", &Resolution.x, 1, 1, 8192,
                    "%d", ImGuiSliderFlags_AlwaysClamp);
    if (resIsSmall)
    {
        ImGui::SetItemTooltip("Smaller than recommended min of {%i, %i, 1}!", minRes2D.x, minRes2D.y);
        ImGui::PopStyleColor();
    }
    else
    {
        ImGui::SetItemTooltip("Recommend at least {%i, %i, 1}", minRes2D.x, minRes2D.y);
    }
    //Correct resolutions that are too large.
    auto countCells = [&]() { return static_cast<uint64_t>(Resolution.x) *
                                     static_cast<uint64_t>(Resolution.y) *
                                     static_cast<uint64_t>(Resolution.z); };
    if (countCells() > maxCellCount)
        Resolution.z = std::max(1ull, maxCellCount / (static_cast<uint64_t>(Resolution.x) * Resolution.y));
    if (countCells() > maxCellCount)
    {
        if (Resolution.x > Resolution.y)
            Resolution.x = std::max(1ull, maxCellCount / static_cast<uint64_t>(Resolution.y));
        else
            Resolution.y = std::max(1ull, maxCellCount / static_cast<uint64_t>(Resolution.x));
    }
    ImGui::Dummy({ 0, 15 });

    //Add/remove layers.
    assert(Gen.NLayers > 0);
    IMGUI_with_Disabled(Gen.NLayers >= Generator::MaxNLayers)
        if (ImGui::Button("Add finer layer"))
    {
        //Add the layer to the tweaker settings.
        //If there's a deleted layer in storage, resurrect it.
        if (Settings.DeletedLayers.empty())
        {
            Settings.PerLayer.emplace_back();
            for (int bankI = 0; bankI < Gen.GetBankCount(Gen.NLayers); ++bankI)
                Settings.PerLayer.back().Bank.emplace_back();
        }
        else
        {
            assert(Settings.DeletedLayers.back().Bank.size() == Gen.GetBankCount(Gen.NLayers));
            Settings.PerLayer.emplace_back(std::move(Settings.DeletedLayers.back()));
            Settings.DeletedLayers.pop_back();
        }

        //Add the layer to the generator settings.
        Gen.NLayers += 1;
        Gen.LayerBorders.emplace_back(std::nullopt);
        Gen.LayerInitialDensities.push_back(0.3f);
        Gen.LayerUpscales.push_back(2);
        for (int bankI = 0; bankI < Gen.GetBankCount(Gen.NLayers - 1); ++bankI)
            Gen.RuleTree.emplace_back(std::array{ false, false, false, true, false, false, false, false, false },
                                      std::array{ false, false, true, true, false, false, false, false, false });
    }
    ImGui::SameLine(0, 20);
    IMGUI_with_Disabled(Gen.NLayers <= 1)
        if (ImGui::Button("Remove finest layer"))
    {
        //Move the tweaker settings for this layer into the graveyard.
        Settings.DeletedLayers.emplace_back(std::move(Settings.PerLayer.back()));
        Settings.PerLayer.pop_back();

        //Remove the layer from the generator settings.
        Gen.NLayers -= 1;
        Gen.LayerBorders.pop_back();
        Gen.LayerInitialDensities.pop_back();
        Gen.LayerUpscales.pop_back();
        Gen.RuleTree.erase(Gen.RuleTree.begin() + Gen.GetFirstBankIdx(Gen.NLayers),
                           Gen.RuleTree.end());
    }
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Horizontal, 8.0f);
    ImGui::Dummy({ 0, 15 });

    //Edit each layer.
    for (int layerI = 0; layerI < Gen.NLayers; ++layerI)
    {
        if (layerI > 0)
        {
            ImGui::Dummy({ 0, 20 });
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Horizontal, 8.0f);
            ImGui::Dummy({ 0, 20 });
        }
        Settings.PerLayer[layerI].RunGUI(
            layerI, Gen,
            std::span{
                &Gen.RuleTree[Gen.GetFirstBankIdx(layerI)],
                static_cast<size_t>(Gen.GetBankCount(layerI))
            }
        );
    }

    ImGui::Dummy({ 0, 20 });
    ImGui::SeparatorEx(ImGuiSeparatorFlags_Horizontal, 8.0f);
    ImGui::Dummy({ 0, 20 });
    ColorScheme::FullImGuiEditor(Coloring);
}
std::unique_ptr<Grid3DSimulator> Tweaker::StartNewRun(uint64_t seed) const
{
    //Tweaks should be truly random -- The incoming seed is only for the run.
    //This way you can re-run a tweak and get new scrambles.
    auto& tweakerRng = ThreadLocalRng();

    //Apply the tweaks to the generator.
    auto newGen = Gen;
    for (int layerI = 0; layerI < Gen.NLayers; ++layerI)
    {
        Settings.PerLayer[layerI].Apply(
            layerI, newGen, tweakerRng,
            std::span{
                &newGen.RuleTree[newGen.GetFirstBankIdx(layerI)],
                static_cast<size_t>(newGen.GetBankCount(layerI))
            }
        );
    }

    //Start running with the tweaked generator.
    //There shouldn't be a problem starting up, so if we hit one then display it.
    std::string warning;
    auto outSim = std::make_unique<Simulator>(
        newGen, Resolution, seed,
        Coloring.get(), &Settings,
        &warning
    );
    if (!warning.empty())
    {
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_WARNING,
            "Problem starting LayeredMoore CA", warning.c_str(),
            SDL_GL_GetCurrentWindow() //Null if this thread has no window, which SDL allows
        );
    }

    return outSim;
}

Simulator::Simulator(const Generator& generator, const glm::ivec3& resolution,
                     uint64_t seed,
                     const ColorScheme* coloring,
                     const TweakerSettings* sourceTweaks,
                     std::string* outWarning)
    : CaState(generator, resolution.x, resolution.y, seed, outWarning),
      Looping(false),
      NextTimeIdx(0)
{
    if (coloring)
        Coloring = coloring->Clone();
    else
        Coloring = std::make_unique<ColorScheme_ByParentStates>(CaState.GeneratorInfo.NLayers, seed);

    if (sourceTweaks)
    {
        SourceSettings = *sourceTweaks;
        assert(SourceSettings.PerLayer.size() == CaState.GeneratorInfo.NLayers);
    }
    else
    {
        SourceSettings = { CaState.GeneratorInfo.NLayers };
    }

    for (int layerI = 0; layerI < CaState.GeneratorInfo.NLayers; ++layerI)
    {
        LayerSpacetimeStates.emplace_back(std::array<size_t, 3>{{
            CaState.LayerStates[layerI].shape()[0],
            CaState.LayerStates[layerI].shape()[1],
            static_cast<size_t>(resolution.z)
        }}, false);
    }
}
glm::vec3 Simulator::GetColorOfOpaqueCell(const glm::ivec3& idx) const
{
    if (Coloring)
        return Coloring->GetColor(*this, idx);
    else
        return glm::vec3(0.8, 0.5, 0.2);
}
bool Simulator::Tick()
{
    Coloring->NLayers = CaState.GeneratorInfo.NLayers;
    Coloring->Refresh();

    int nLayers = static_cast<int>(LayerSpacetimeStates.size()),
        nSlices = static_cast<int>(LayerSpacetimeStates.back().shape()[2]);
    if (!Looping && NextTimeIdx >= nSlices)
        return false;
    NextTimeIdx %= nSlices;

    CaState.Update();
    for (int layerI = 0; layerI < nLayers; ++layerI)
        xt::view(LayerSpacetimeStates[layerI], xt::all(), xt::all(), static_cast<size_t>(NextTimeIdx)) = CaState.LayerStates[layerI];

    NextTimeIdx += 1;
    return true;
}

void ColorScheme_ByParentStates::Refresh()
{
    ColorScheme::Refresh();

    auto nExpectedColors = size_t(1) << static_cast<size_t>(NLayers - 1);
    auto rng = SeedRng(Seed, 0x11110010ffabc);

    PrecomputedValues.clear();
    for (int i = 0; i < nExpectedColors; ++i)
    {
        //Annoyingly, evaluation order of multiple 'rng()' in one expressoion is not guaranteed.
        auto f1 = Rng32Float01(rng),
             f2 = Rng32Float01(rng),
             f3 = Rng32Float01(rng);
        PrecomputedValues.push_back(glm::rgbColor(glm::vec3(
            f1 * 360,
            glm::mix(0.3f, 0.85f, f2),
            glm::mix(0.5f, 0.9f, f3)
        )));
    }
}
glm::vec3 ColorScheme_ByParentStates::GetColor(const Simulator& sim, const glm::ivec3& cellIdx) const
{
    assert(NLayers == sim.CaState.GeneratorInfo.NLayers);
    assert(PrecomputedValues.size() == (size_t(1) << static_cast<size_t>(NLayers - 1)));

    auto parentStateIdx = sim.CaState.GeneratorInfo.PackParentStates(
        NLayers - 1,
        [&](int parentI) -> bool
        {
            int pX = sim.CaState.LayerParentCoordsBuffer[parentI][0](cellIdx.x),
                pY = sim.CaState.LayerParentCoordsBuffer[parentI][1](cellIdx.y);
            return sim.LayerSpacetimeStates[parentI](pX, pY, cellIdx.z);
        }
    );
    return PrecomputedValues[parentStateIdx];
}
bool ColorScheme_ByParentStates::DoImGuiEditor()
{
    bool result = false;

    if (ImGui::InputScalar("Seed", ImGuiDataType_U64, &Seed,
                           nullptr, nullptr, //No +/- step buttons
                           "%016llX",
                           ImGuiInputTextFlags_CharsHexadecimal |
                             ImGuiInputTextFlags_CharsUppercase))
    {
        result = true;
        Refresh();
    }

    //TODO: Visualize the colors with a litle tree of squares

    return result;
}