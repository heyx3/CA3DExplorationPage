//Generated output of an external project; don't edit by hand.
#include "Moore2DDatabase.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <vector>


//The database is an enormous literal array of bytes,
//   which we hide from code-analysis tools.
//This is why we recommend '-D_CLANGD=1' over in the header.
#if defined(__INTELLISENSE__) || defined(__RESHARPER__) || defined(__JETBRAINS_IDE__) || defined(_CLANGD)
    #define MOORE_2D_DATABASE_INTELLISENSE 1
#else
    #define MOORE_2D_DATABASE_INTELLISENSE 0
#endif

namespace Moore2DDatabase
{
    #if MOORE_2D_DATABASE_INTELLISENSE
        const std::uint64_t RuleBankBits[NRuleBanks][8] = { };
        const std::uint64_t RuleBankParameters[NRuleBanks] = { };
    #else
        const std::uint64_t RuleBankBits[NRuleBanks][8] = {
            #define CAHRD_BITS
            #include "Moore2DDatabase.inl"
            #undef CAHRD_BITS
        };
        const std::uint64_t RuleBankParameters[NRuleBanks] = {
            #define CAHRD_PARAMETERS
            #include "Moore2DDatabase.inl"
            #undef CAHRD_PARAMETERS
        };
    #endif


    namespace
    {
        //Whether this platform's bitset stores its bits in the same order as our packed words.
        //If so then unpacking a rule is just a bit_cast.
        constexpr bool BitsetMatchesWords =
            std::bit_cast<std::array<std::uint64_t, 8>>(std::bitset<512>{ 0x0123456789abcdef })[0] == 0x0123456789abcdef;

        //Converts packed words to a bitset, regardless of the bitset's memory layout.
        std::bitset<512> UnpackBits(const std::uint64_t (&words)[8])
        {
            if constexpr (BitsetMatchesWords)
            {
                return std::bit_cast<std::bitset<512>>(std::to_array(words));
            }
            else
            {
                std::bitset<512> output;
                for (std::uint32_t i = 0; i < 512; ++i)
                    output[i] = ((words[i / 64] >> (i % 64)) & 1) != 0;
                return output;
            }
        }

        //Turns simple seeds (e.g. a counter) into random-looking numbers.
        //This is the finalizer from MurmurHash3. Note that it leaves 0 unchanged.
        std::uint32_t ScrambleBits(std::uint32_t u)
        {
            u ^= u >> 16;
            u *= 0x85ebca6bu;
            u ^= u >> 13;
            u *= 0xc2b2ae35u;
            u ^= u >> 16;
            return u;
        }
    }

    float RuleParameter::Normalize(float value) const
    {
        MOORE_2D_DATABASE_ASSERT(CellBounds.size() >= 2);
        if (Max() <= Min())
            return 0.0f;

        //Find the bucket. Values outside the family's range use the first or last one.
        auto innerBounds = CellBounds.subspan(1, CellBounds.size() - 2);
        auto bucketI = static_cast<std::size_t>(std::upper_bound(innerBounds.begin(), innerBounds.end(), value) -
                                                innerBounds.begin());

        //Get the interpolant within the bucket, then across all buckets.
        float bucketMin = CellBounds[bucketI],
              bucketMax = CellBounds[bucketI + 1],
              localT = (value - bucketMin) / (bucketMax - bucketMin);
        return (bucketI + localT) / (CellBounds.size() - 1);
    }
    float RuleParameter::Denormalize(float t) const
    {
        MOORE_2D_DATABASE_ASSERT(CellBounds.size() >= 2);
        int nBuckets = static_cast<int>(CellBounds.size()) - 1,
            bucketI = std::clamp(static_cast<int>(t * nBuckets), 0, nBuckets - 1);

        //Get the interpolant *within* the bucket.
        float localT = (t * nBuckets) - bucketI;

        //Interpolate across the bucket.
        float bucketMin = CellBounds[bucketI],
              bucketMax = CellBounds[bucketI + 1];
        return bucketMin + ((bucketMax - bucketMin) * localT);
    }

    RuleBankData GetRuleBank(std::uint32_t ruleIdx)
    {
        std::uint32_t familyIdx = 0;
        while (ruleIdx >= RuleFamilies[familyIdx].FirstIdx + RuleFamilies[familyIdx].Count)
            familyIdx += 1;
        const auto& family = RuleFamilies[familyIdx];

        RuleBankData output{ UnpackBits(RuleBankBits[ruleIdx]), familyIdx, { } };

        for (std::uint32_t i = 0; i < family.NParameters; ++i)
        {
            const auto& parameter = family.Parameters[i];
            auto steps = static_cast<std::uint32_t>((RuleBankParameters[ruleIdx] >> (16 * i)) & 0xffff);
            output.Parameters[i] = parameter.Min() + ((parameter.Max() - parameter.Min()) * (steps / 65534.0f));
        }

        return output;
    }

    int FindBestRules(int familyIdx,
                      std::span<const float> paramTargets, std::span<const float> paramImportances,
                      std::span<int> outRuleBankIdcs, std::span<float> outScore,
                      std::uint32_t seed)
    {
        seed = ScrambleBits(seed);

        //Check on the spans.
        MOORE_2D_DATABASE_ASSERT(outScore.empty() || outScore.size() == outRuleBankIdcs.size());
        MOORE_2D_DATABASE_ASSERT(paramTargets.size() == paramImportances.size());
        if (outRuleBankIdcs.empty())
            return 0;

        //Grab the family.
        MOORE_2D_DATABASE_ASSERT(familyIdx >= 0 && familyIdx < static_cast<int>(NRuleFamilies));
        const auto& family = RuleFamilies[familyIdx];
        MOORE_2D_DATABASE_ASSERT(family.NParameters == paramTargets.size());

        //Whether or not the user wants 'outScore', we need it as a temp array during sorting.
        //Its memory is kept for later calls.
        thread_local std::vector<float> _outScore;
        if (outScore.empty())
        {
            _outScore.resize(outRuleBankIdcs.size());
            outScore = _outScore;
        }

        //Precompute the exponents used to weight each param.
        std::array<double, MaxRuleParameters> paramCurves{ };
        for (std::uint32_t paramI = 0; paramI < family.NParameters; ++paramI)
            if (paramImportances[paramI] > 0)
                paramCurves[paramI] = 1.0 / paramImportances[paramI];

        //Equally-good rules are kept in the order we visit them, so randomize that order.
        //Start at a random rule and take steps of a random size, wrapping around.
        //If the step size has no common factors with the rule count,
        //   every rule is visited exactly once.
        //A seed of 0 visits the rules in their original order.
        std::uint32_t ruleI = seed % family.Count,
                      ruleStep = 1 + ((seed / family.Count) % family.Count);
        while (std::gcd(ruleStep, family.Count) != 1)
            ruleStep += 1;
        ruleStep %= family.Count;

        //If the database becomes much bigger, we may need spatial acceleration
        //   to narrow down the search for the best fits.
        //For now we can just check every rule in the family.
        int nSoFar = 0,
            nMax = static_cast<int>(outRuleBankIdcs.size());
        for (std::uint32_t i = 0; i < family.Count;    ++i, ruleI = (ruleI + ruleStep) % family.Count)
        {
            auto rule = GetRuleBank(family.FirstIdx + ruleI);

            //Compute the error score at double-precision due to the potential high exponents involved.
            //Compare *normalized* values, so that each error ranges from 0 to 1,
            //   due to our exponent-based weighting.
            double error = 0;
            for (std::uint32_t paramI = 0; paramI < family.NParameters; ++paramI)
            {
                if (paramImportances[paramI] <= 0)
                    continue;

                float value = family.Parameters[paramI].Normalize(rule.Parameters[paramI]);
                error += std::pow(std::abs(value - paramTargets[paramI]), paramCurves[paramI]);
            }
            float errorF = static_cast<float>(error);

            //If the error is impressively low, add it as an option.
            //We could do binary search, but in practice the output list is usually tiny.
            //It might even be faster to do a branchless linear search!
            int insertionI = 0;
            while (insertionI < nSoFar && outScore[insertionI] <= errorF)
                insertionI += 1;
            if (insertionI < nMax)
            {
                //Push the subsequent ones back by one. If the list is full then the last one drops off.
                nSoFar = std::min(nSoFar + 1, nMax);
                for (int pushI = nSoFar - 1; pushI > insertionI; --pushI)
                {
                    outRuleBankIdcs[pushI] = outRuleBankIdcs[pushI - 1];
                    outScore[pushI] = outScore[pushI - 1];
                }

                //Insert the new one.
                outRuleBankIdcs[insertionI] = static_cast<int>(family.FirstIdx + ruleI);
                outScore[insertionI] = errorF;
            }
        }

        return nSoFar;
    }

    int FindBestRule(int familyIdx,
                     std::span<const float> paramTargets, std::span<const float> paramImportances,
                     std::uint32_t seed, int nChoices,
                     float* outError)
    {
        MOORE_2D_DATABASE_ASSERT(familyIdx >= 0 && familyIdx < static_cast<int>(NRuleFamilies));
        MOORE_2D_DATABASE_ASSERT(nChoices > 0);
        nChoices = std::clamp(nChoices, 1, static_cast<int>(RuleFamilies[familyIdx].Count));

        //Find the best choices. The list's memory is kept for later calls.
        thread_local std::vector<int> choices;
        choices.resize(nChoices);
        int nFound = FindBestRules(familyIdx, paramTargets, paramImportances, choices, { }, seed);
        MOORE_2D_DATABASE_ASSERT(nFound > 0);

        //Offset the seed so that this choice is unrelated to the search order,
        //   and so that a seed of 0 doesn't always pick the best match.
        int chosenRule = choices[ScrambleBits(seed + 0x9e3779b9u) % nFound];

        if (outError != nullptr)
        {
            const auto& family = RuleFamilies[familyIdx];
            auto rule = GetRuleBank(static_cast<std::uint32_t>(chosenRule));

            float totalError = 0,
                  totalImportance = 0;
            for (std::uint32_t paramI = 0; paramI < family.NParameters; ++paramI)
            {
                if (paramImportances[paramI] <= 0)
                    continue;

                float value = family.Parameters[paramI].Normalize(rule.Parameters[paramI]);
                totalError += paramImportances[paramI] * std::abs(value - paramTargets[paramI]);
                totalImportance += paramImportances[paramI];
            }
            *outError = (totalImportance > 0) ? (totalError / totalImportance) : 0.0f;
        }

        return chosenRule;
    }
}
