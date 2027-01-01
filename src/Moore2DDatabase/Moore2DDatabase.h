//Generated output of an external project; don't edit by hand.
//Requires C++20.

//If running in clangd, recommend adding '-D_CLANGD=1'
//   to the CompileFlags in your .clangd file.
//This will reduce code-analysis bloat.

#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <span>

//If you want to attach DLL import/export statements to stuff, define this token.
#ifndef MOORE_2D_DATABASE_API
    #define MOORE_2D_DATABASE_API
#endif

//If you want to use a different assert macro (e.g. Unreal's 'check'), define this token.
#ifndef MOORE_2D_DATABASE_ASSERT
    #include <cassert>
    #define MOORE_2D_DATABASE_ASSERT assert
#endif

//The results of a large search across possible 2D Moore rulesets.
//There are 2^512 possible ones so this is nowhere near complete,
//    but we have a wide variety of rules sorted into broad families
//    and then by 1-4 parameters within each family.
//
//There are also some helpers: tooltips, FindBestRules(), FindBestRule()
namespace Moore2DDatabase
{
    inline constexpr std::uint32_t NRuleBanks = 59067,
                                   NRuleFamilies = 5,
                                   MaxRuleParameters = 4;

    //The data for each 'RuleParameter::CellBounds'.
    namespace CellBounds
    {
        inline constexpr float Loop_Blinking[] = { 0.0f, 0.02f, 0.1f, 0.3f, 0.5f, 0.7f, 0.9f, 1.0f };
        inline constexpr float Loop_Density[] = { 0.15001085f, 0.2f, 0.3f, 0.45f, 0.6f, 0.8f, 0.8499892f };
        inline constexpr float Loop_Compactness[] = { -0.25417405f, 0.1f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.91741675f };
        inline constexpr float Loop_Regrowth[] = { 0.0f, 0.02f, 0.1f, 0.2f, 0.35f, 0.6f, 1.0f };
        inline constexpr float Drift_Heading[] = { 0.0f, 0.05f, 0.95f, 1.0f };
        inline constexpr float Drift_Speed[] = { 0.16666667f, 0.4f, 0.7f, 0.95f, 1.2f, 1.4142135f };
        inline constexpr float Drift_Density[] = { 0.020001447f, 0.05f, 0.1f, 0.2f, 0.3f, 0.45f, 0.6f, 0.760281f };
        inline constexpr float Drift_Compactness[] = { -0.22693042f, 0.1f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9379585f };
        inline constexpr float Level_Density[] = { 0.0f, 0.02f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 0.98f, 1.0f };
        inline constexpr float Level_Settling[] = { 0.0036609299f, 0.2f, 0.4f, 0.6f, 0.8f, 0.9f, 0.95f, 0.995f, 1.0f };
        inline constexpr float Level_Compactness[] = { -0.24543348f, 0.1f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.94909966f };
        inline constexpr float Level_Friendly[] = { 0.0009765625f, 0.05f, 0.15f, 0.3f, 0.45f, 0.6f, 0.75f, 0.9f, 1.0f };
        inline constexpr float Unstable_Friendly[] = { 0.0037137545f, 0.05f, 0.15f, 0.3f, 0.45f, 0.6f, 0.75f, 0.9f, 0.99663365f };
        inline constexpr float Unstable_Stability[] = { 0.26982555f, 0.6f, 0.68f, 0.75f, 0.8f, 0.85f, 0.97688407f };
        inline constexpr float Unstable_Vigor[] = { 0.25006366f, 0.6f, 0.75f, 0.9f, 0.96f, 0.985f, 1.0f };
        inline constexpr float Unstable_Compactness[] = { -0.18231481f, 0.1f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.896638f };
        inline constexpr float Wacky_Settling[] = { 0.027593788f, 0.2f, 0.4f, 0.6f, 0.8f, 0.9f, 0.95f, 0.995f, 1.0f };
        inline constexpr float Wacky_Density[] = { 0.0f, 0.05f, 0.1f, 0.2f, 0.3f, 0.45f, 0.6f, 0.8f, 1.0f };
        inline constexpr float Wacky_Compactness[] = { -0.19957812f, 0.1f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.95331025f };
    }

    //One way of classifying rules within a single family, as a scalar.
    //You can call "Normalize()" to map reported values to the 0-1 range.
    struct RuleParameter
    {
        const char *Name, *Tooltip;

        //Rulesets are grouped into buckets along this parameter, with uneven spacing.
        //This array contains the bounds of those buckets:
        //   the first value is the min parameter across the entire family,
        //   intermediate values indicate the starting value for each subsequent bucket,
        //   and the last value is the max across the entire family.
        std::span<const float> CellBounds;

        constexpr float Min() const { return CellBounds.front(); }
        constexpr float Max() const { return CellBounds.back(); }

        //Maps actual parameter values to the range 0-1, giving every bucket an equal share of that range.
        MOORE_2D_DATABASE_API float Normalize(float value) const;
        //Maps a linear 0-1 value to actual parameter values,
        //   based on this family's parameter range and nonlinear distribution.
        //The inverse of 'Normalize()'.
        MOORE_2D_DATABASE_API float Denormalize(float t) const;
    };

    //A general kind of behavior that rulesets can exhibit.
    //Within each family are 0-4 "parameters" to further specify the behavior.
    //Each ruleset goes into one family and has a value for each of that family's parameters.
    struct RuleFamily
    {
        const char *Name, *Tooltip;
        std::uint32_t FirstIdx, Count;

        std::uint32_t NParameters;
        std::array<RuleParameter, MaxRuleParameters> Parameters;
    };

    inline constexpr RuleFamily RuleFamilies[NRuleFamilies] = {
        {
            "loop", "Settles into some mix of static shapes and oscillators (in 3D, pillars and repeated shapes).",
            0, 17424,
            4, {{
                { "blinking", "Proportion of cells that are usually left oscillating: 0 is completely frozen, 1 is completely flashing.",
                  CellBounds::Loop_Blinking },
                { "density", "Average share of cells which stay alive once things have settled.",
                  CellBounds::Loop_Density },
                { "compactness", "Size of the objects this rule creates; low values correspond to a noisy/textural output and large ones to a structured output.",
                  CellBounds::Loop_Compactness },
                { "regrowth", "How dense this rule grows from a nearly empty start.",
                  CellBounds::Loop_Regrowth }
            }}
        },
        {
            "drift", "Pushes structures across the grid (in 3D, produces a slope/leaning structure).",
            17424, 11841,
            4, {{
                { "heading", "Direction of travel: 0 is along an axis, 1 along a diagonal, and between them is a mixture. Most rules are near 0, 0.5, and 1.",
                  CellBounds::Drift_Heading },
                { "speed", "Amount of movement to expect per tick.",
                  CellBounds::Drift_Speed },
                { "density", "Average share of cells which stay alive once things have settled.",
                  CellBounds::Drift_Density },
                { "compactness", "Size of the objects this rule creates; low values correspond to a noisy/textural output and large ones to a structured output.",
                  CellBounds::Drift_Compactness }
            }}
        },
        {
            "level", "These rulesets turn most initial states into the same kind of final state, with a near-constant density. Rules of density 0 reliably kill everything; rules of density 1 reliably fill everything.",
            29265, 17684,
            4, {{
                { "density", "Usual share of cells which stay alive once things have settled.",
                  CellBounds::Level_Density },
                { "settling", "How fully this rule comes to rest, as the share of cells that stay the same each tick in the long run: 1 is completely at rest, 0 is every cell changing on every tick.",
                  CellBounds::Level_Settling },
                { "compactness", "Size of the objects this rule creates; low values correspond to a noisy/textural output and large ones to a structured output.",
                  CellBounds::Level_Compactness },
                { "friendly", "How active the rule is, and how far that activity reaches, when fed lots of new material from its border.",
                  CellBounds::Level_Friendly }
            }}
        },
        {
            "unstable", "Collapses almost at once when very dense, and seldom recovers alone, but living material beside it often grows back in. Medium densities usually last; sparse ones may die out, stay sparse or grow.",
            46949, 4780,
            4, {{
                { "friendly", "How active the rule is when fed lots of new material from its border.",
                  CellBounds::Unstable_Friendly },
                { "stability", "How dense a scene can be before this rule makes it collapse.",
                  CellBounds::Unstable_Stability },
                { "vigor", "How little material this rule needs to get going: near 1 it grows from a few cells, at 0.5 a scene less than half full dies out or is left with scraps.",
                  CellBounds::Unstable_Vigor },
                { "compactness", "Size of the objects this rule creates; low values correspond to a noisy/textural output and large ones to a structured output.",
                  CellBounds::Unstable_Compactness }
            }}
        },
        {
            "wacky", "A grab-bag of rules that fit no other family. Who knows what they do!",
            51729, 7338,
            3, {{
                { "settling", "How fully this rule comes to rest, as the share of cells that stay the same each tick in the long run: 1 is completely at rest, 0 is every cell changing on every tick.",
                  CellBounds::Wacky_Settling },
                { "density", "Average share of cells which stay alive once things have settled.",
                  CellBounds::Wacky_Density },
                { "compactness", "Size of the objects this rule creates; low values correspond to a noisy/textural output and large ones to a structured output.",
                  CellBounds::Wacky_Compactness }
            }}
        },
    };


    //The packed data for every rule, grouped by family.
    //Use 'GetRuleBank()' to extract data from it.
    MOORE_2D_DATABASE_API extern const std::uint64_t RuleBankBits[NRuleBanks][8];
    MOORE_2D_DATABASE_API extern const std::uint64_t RuleBankParameters[NRuleBanks];

    struct RuleBankData
    {
        //The new state for each pattern, indexed by (self << 8) | neighborByte.
        //Neighbor bits, with rows going down:
        //    7 6 5
        //    4 . 3
        //    2 1 0
        std::bitset<512> Bits;

        std::uint32_t FamilyIdx;

        //This rule's values for each of the 0-4 parameters in its family.
        //They were originally unorm16 values, so precision is range/65536.
        std::array<float, MaxRuleParameters> Parameters;
    };

    //Unpacks one rule given its global index (from 0 to NRuleBanks-1).
    MOORE_2D_DATABASE_API RuleBankData GetRuleBank(std::uint32_t ruleIdx);

    //Finds up to the best N rules in the given family,
    //   matching against the given desired parameters.
    //Outputs into the given span of results (from best- to worst-matching),
    //   and returns how many results were actually found
    //   (almost always will match the size of the span).
    //
    //Parameter values should be normalized 0-1 (see 'RuleParameter::Normalize()').
    //Importance values are also 0-1, where 0 means "has no bearing".
    //
    //Equally-good rules are ordered by their index,
    //   but you can shuffle that by passing a nonzero seed.
    //
    //'outScore' may be either empty, or a parallel array to 'outRuleBankIdcs'
    //   which stores the error score of each element (smaller is better).
    MOORE_2D_DATABASE_API int FindBestRules(int familyIdx,
                                            std::span<const float> paramTargets, std::span<const float> paramImportances,
                                            std::span<int> outRuleBankIdcs, std::span<float> outScore,
                                            std::uint32_t seed = 0);

    //Picks one rule in the given family that closely matches the desired parameters,
    //   and returns its global index.
    //See 'FindBestRules()' for an explanation of the targets and importances.
    //
    //The function picks up to the N best options (1 by default),
    //   then selects among them with uniform-randomness.
    //Randomness is controlled with 'seed' (0 by default),
    //   including to break ties when gathering the N rules.
    //
    //'outError', if given, will report the chosen rule's weighted distance
    //   from your target parameters.
    //If 0, then it matched them perfectly.
    //If 1, then all the relevant parameters were on opposite extremes of the slider.
    MOORE_2D_DATABASE_API int FindBestRule(int familyIdx,
                                           std::span<const float> paramTargets, std::span<const float> paramImportances,
                                           std::uint32_t seed = 0, int nChoices = 1,
                                           float* outError = nullptr);
}
