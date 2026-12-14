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
        assert(!original[0].endBendPoints && !original[1].startBendPoints);

        float previous = 0;
        for (float strength : {0.1f, 0.2f, 0.25f, 0.5f, 0.9f, 1.f})
        {
            s.gapBend = strength;
            assert(Generate(start, end, s, bent));
            const auto& left = bent[0];
            const auto& right = bent[1];
            assert(!left.startBendPoints && !right.endBendPoints);
            assert(left.endBendPoints >= 2 && left.endBendPoints == right.startBendPoints);
            assert(left.points.size() == original[0].points.size() + left.endBendPoints);
            assert(right.points.size() == original[1].points.size() + right.startBendPoints);
            assert(std::equal(original[0].points.begin(), original[0].points.end(), left.points.begin()));
            assert(std::equal(original[1].points.begin(), original[1].points.end(),
                              right.points.begin() + right.startBendPoints));

            const auto& a = left.points.back();
            const auto& b = right.points.front();
            const float dz = a.z - original[0].points.back().z;
            assert(dz * (b.z - original[1].points.front().z) < 0 && std::abs(dz) > previous);
            previous = std::abs(dz);

            // The last playable edge must launch along the arc tangent in both directions.
            const float angle = (overlap > 0 ? -1.f : 1.f) * strength * 3.14159265f;
            const auto checkLaunch = [&](Position entry, Position joint, Position from, Position to)
            {
                const float launch = std::atan2(joint.z - entry.z, joint.x - entry.x) + angle;
                const float x = to.x - from.x, z = to.z - from.z;
                const float length = std::hypot(x, z);
                assert(std::abs(x / length - std::cos(launch)) < 0.0001f);
                assert(std::abs(z / length - std::sin(launch)) < 0.0001f);
            };
            const auto& mainLeft = original[0].points;
            checkLaunch(mainLeft[mainLeft.size() - 2], mainLeft.back(), left.points[left.points.size() - 2], a);
            checkLaunch(original[1].points[1], original[1].points[0], right.points[1], b);
        }
    }

    // A middle segment can have a playable arc on both sides.
    s.segmentCount = 3;
    s.gapCount = 2;
    s.gapBend = 1;
    assert(Generate(start, {0, 100, 0}, s, bent));
    assert(bent[1].startBendPoints > 0 && bent[1].endBendPoints > 0);
    const auto& middle = bent[1].points;
    assert(middle.size() == static_cast<std::size_t>(s.samplesPerSegment +
           bent[1].startBendPoints + bent[1].endBendPoints));
    assert(middle.front().y > middle[1].y && middle.back().y < middle[middle.size() - 2].y);

    s.segmentCount = 5;
    s.gapCount = 2;
    s.endBend = 0.04f;
    assert(Generate(start, {0, 100, 0}, s, bent));
    int gaps = 0;
    for (std::size_t i = 1; i < bent.size(); ++i)
    {
        assert(bent[i - 1].endBendPoints == bent[i].startBendPoints);
        gaps += bent[i].startBendPoints > 0;
    }
    assert(gaps == s.gapCount);
    for (float invalid : {-0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN()})
    {
        s.gapBend = invalid;
        assert(!Generate(start, end, s, bent));
    }
}
