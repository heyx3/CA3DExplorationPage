#include "utils.hpp"


using namespace CALevelGen;

pcg32& CALevelGen::ThreadLocalRng()
{
    thread_local pcg32 rng{ std::random_device{ }() };
    return rng;
}