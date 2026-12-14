// From a Developer Command Prompt: cl /std:c++20 /EHsc tests\lineGapBend.cpp && lineGapBend.exe
#include "../fx/projectFiles/systems/lineGenerationSystem.h"
#include <cassert>
#include <limits>

int main()
{
    using namespace LineGeneration;
    Settings s;
    s.segmentCount = 2;
    s.gapCount = 1;
    s.gapLength = 6;
    s.minSegmentLength = 4;
    const Position start{0, 0, 0}, end{60, 0, 0};
    std::vector<Segment> original, bent;

    for (float overlap : {0.f, 3.f})
    {
        s.gapOverlap = overlap;
        s.gapBend = 0;
        assert(Generate(start, end, s, original));
        assert(!original[0].endTip.count && !original[1].startTip.count);

        float previous = 0;
        for (float strength : {0.25f, 0.5f, 0.9f, 1.f})
        {
            s.gapBend = strength;
            assert(Generate(start, end, s, bent));
            assert(bent[0].points == original[0].points && bent[1].points == original[1].points);
            assert(!bent[0].startTip.count && !bent[1].endTip.count);
            const auto& left = bent[0].endTip;
            const auto& right = bent[1].startTip;
            assert(left.count > 0 && right.count > 0);
            const Position a = left.offsets[left.count - 1], b = right.offsets[right.count - 1];
            assert(a.z * b.z < 0 && std::abs(a.z) > previous);
            previous = std::abs(a.z);
            if (strength == 1)
            {
                // A hook must turn back locally, even on an otherwise straight segment.
                assert(left.offsets[0].x > 0 && a.x < left.offsets[left.count - 2].x);
                assert(right.offsets[0].x < 0 && b.x > right.offsets[right.count - 2].x);
            }
        }
    }

    s.segmentCount = 5;
    s.gapCount = 2;
    s.endBend = 0.04f;
    assert(Generate(start, {0, 100, 0}, s, bent));
    int gaps = 0;
    for (std::size_t i = 1; i < bent.size(); ++i)
    {
        assert(bent[i - 1].endTip.count == bent[i].startTip.count);
        gaps += bent[i].startTip.count > 0;
    }
    assert(gaps == s.gapCount);
    for (float invalid : {-0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN()})
    {
        s.gapBend = invalid;
        assert(!Generate(start, end, s, bent));
    }
}
