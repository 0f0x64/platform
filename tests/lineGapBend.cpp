// From a Developer Command Prompt: cl /std:c++20 /EHsc tests\lineGapBend.cpp && lineGapBend.exe
#include "../fx/projectFiles/systems/lineGenerationSystem.h"
#include <cassert>
#include <limits>

static double tipLength(const LineGeneration::Segment& segment, bool forward)
{
    const auto& p = segment.points;
    const int first = forward ? static_cast<int>(p.size()) - 1 - segment.endBendPoints : 0;
    const int count = forward ? segment.endBendPoints : segment.startBendPoints;
    double length = 0;
    for (int i = first; i < first + count; ++i)
        length += std::hypot(p[i + 1].x - p[i].x, p[i + 1].y - p[i].y, p[i + 1].z - p[i].z);
    return length;
}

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

    // Length is measured along the playable chords. The central curve
    // stays in place, even with overlapping rails.
    for (float overlap : {0.f, 3.f})
    {
        s.gapOverlap = overlap;
        s.gapBend = 0.25f;
        s.endBend = 0.04f;
        s.gapBendLength = 0;
        assert(Generate(start, end, s, original));
        for (float length : {0.5f, 1.1f, 1.75f})
        {
            s.gapBendLength = length;
            assert(Generate(start, end, s, bent));
            for (int side : {0, 1})
            {
                const auto& rail = bent[side];
                assert(std::abs(tipLength(rail, side == 0) - length) < 0.00002);
                assert(std::equal(rail.points.begin() + rail.startBendPoints, rail.points.end() - rail.endBendPoints,
                                  original[side].points.begin() + rail.startBendPoints));
            }
        }
    }

    // Compare the turn relative to its incoming tangent, not the world axes.
    s.gapOverlap = 0;
    s.gapBendLength = 1.1f;
    const auto tipTurn = [&](float endBend, bool atExit)
    {
        s.endBend = endBend;
        assert(Generate(start, end, s, bent));
        const auto& p = bent.front().points;
        const auto joint = p.size() - 1 - bent.front().endBendPoints;
        const auto angle = [&](std::size_t i) { return std::atan2(p[i + 1].z - p[i].z, p[i + 1].x - p[i].x); };
        assert(std::abs(angle(joint) - angle(joint - 1)) < 0.0001f);
        return angle(atExit ? p.size() - 2 : joint + 1) - angle(joint);
    };
    const auto initialTurn = tipTurn(0.f, false);
    assert(tipTurn(0.04f, false) < initialTurn);
    assert(std::abs(tipTurn(0.04f, true) - 0.78539816f) < 0.0001f);

    s.gapBendLength = 100;
    assert(Generate(start, end, s, bent));
    assert(bent[0].points.back().x < bent[1].points.front().x);
    assert(Generate(start, {14, 0, 0}, s, bent));
    assert(std::abs(tipLength(bent[0], true) - 2.0) < 0.00002);
    assert(std::abs(tipLength(bent[1], false) - 2.0) < 0.00002);
    s.gapCount = 0;
    assert(Generate(start, end, s, bent));
    assert(!bent[0].endBendPoints && !bent[1].startBendPoints);
    s.gapCount = 1;
    s.gapBend = 0;
    assert(Generate(start, end, s, bent));
    assert(!bent[0].endBendPoints && !bent[1].startBendPoints);
    for (float invalid : {-0.1f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        s.gapBendLength = invalid;
        assert(!Generate(start, end, s, bent));
    }
    s.gapBendLength = 0;
    s.endBend = 0;
    s.gapOverlap = 3;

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
