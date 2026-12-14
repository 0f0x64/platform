#pragma once

#include "starGenerationTypes.h"
#include <algorithm>
#include <cstdint>
#include <random>
#include <set>
#include <utility>
#include <vector>

namespace LineGeneration
{
    using Position = StarGeneration::Position;

    struct Segment
    {
        std::vector<Position> points;
        // Already sampled arcs, excluding their shared endpoints with the main curve.
        int startBendPoints = 0;
        int endBendPoints = 0;
    };

    struct Connection
    {
        std::size_t sourceStarIndex = 0;
        std::size_t targetStarIndex = 0;
        std::vector<Segment> segments;
    };

    struct Settings
    {
        int segmentCount = 3;
        int gapCount = 2;
        float gapLength = 10;
        float minSegmentLength = 1;
        float maxSegmentLength = 1000;
        float overlap = 0;
        float endBend = 0; // S-shaped bend along the whole segment.
        int samplesPerSegment = 17;
        std::uint32_t seed = 42;
        // A positive overlap replaces a longitudinal gap with neighboring ends.
        float gapOverlap = 0;
        float gapLateralSeparation = 2;
        float gapBend = 0; // Fraction of a half turn at a gap: 0 = off, 0.5 = 90 degrees, 1 = 180 degrees.

        bool IsValid() const
        {
            return segmentCount >= 1 && segmentCount <= 4000 && gapCount >= 0 && gapCount < segmentCount &&
                   samplesPerSegment >= 5 && samplesPerSegment <= 2000 && std::isfinite(gapLength) && gapLength >= 0 &&
                   (gapCount == 0 || gapLength > 0 || gapOverlap > 0) &&
                   std::isfinite(minSegmentLength) && minSegmentLength > 0 &&
                   std::isfinite(maxSegmentLength) && maxSegmentLength >= minSegmentLength && std::isfinite(overlap) &&
                   overlap >= 0 && overlap < minSegmentLength && std::isfinite(endBend) && endBend >= 0 &&
                   std::isfinite(gapOverlap) && gapOverlap >= 0 && gapOverlap < minSegmentLength &&
                   std::isfinite(gapLateralSeparation) && gapLateralSeparation > 0 &&
                   std::isfinite(gapBend) && gapBend >= 0 && gapBend <= 1;
        }
    };

    inline bool Generate(
        const Position& start, const Position& end, const Settings& settings, std::vector<Segment>& output)
    {
        if (!start.IsFinite() || !end.IsFinite() || !settings.IsValid())
        {
            return false;
        }

        const double dx = static_cast<double>(end.x) - start.x;
        const double dy = static_cast<double>(end.y) - start.y;
        const double dz = static_cast<double>(end.z) - start.z;
        const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (distance < 0.00001)
        {
            return false;
        }

        const double minLength = settings.minSegmentLength;
        const double maxLength = settings.maxSegmentLength;
        const int overlapCount = settings.segmentCount - 1 - settings.gapCount;
        const double gapAdvance = settings.gapOverlap > 0 ? -settings.gapOverlap : settings.gapLength;
        const double gapOffset = settings.gapOverlap > 0 ? settings.gapLateralSeparation * 0.5 : 0.0;
        double remainingLength = distance - settings.gapCount * gapAdvance +
                                 overlapCount * static_cast<double>(settings.overlap);
        if (settings.gapCount > 0 && gapOffset > 0 &&
            (remainingLength < settings.segmentCount * minLength || remainingLength > settings.segmentCount * maxLength))
        {
            return false;
        }

        std::mt19937 random(settings.seed);
        const auto nextRandom = [&] { return static_cast<double>(random()) / (std::mt19937::max)(); };
        std::vector<int> gapMask(settings.segmentCount - 1);
        std::fill_n(gapMask.begin(), settings.gapCount, 1);
        for (int i = static_cast<int>(gapMask.size()) - 1; i > 0; --i)
        {
            std::swap(gapMask[i], gapMask[random() % (i + 1)]);
        }

        double nx = -dz, ny = 0, nz = dx;
        if (std::abs(dx) + std::abs(dz) < distance * 0.001)
        {
            nx = 0;
            ny = -dz;
            nz = dy;
        }
        const double normalLength = std::sqrt(nx * nx + ny * ny + nz * nz);
        nx /= normalLength;
        ny /= normalLength;
        nz /= normalLength;

        // Continue the endpoint tangent with a circular arc in the bend plane.
        // Curl away from the adjacent rail at overlaps and into the opening at gaps.
        const double gapRadius = gapOffset > 0 ? gapOffset : settings.gapLength * 0.25;
        const double sweep = settings.gapBend * 3.141592653589793;
        constexpr int stepsPerHalfTurn = 10;
        const int steps = static_cast<int>(std::ceil(settings.gapBend * stepsPerHalfTurn));
        const int bendPoints = steps > 0 ? steps + 1 : 0;
        const double turn = gapOffset > 0 ? -1.0 : 1.0;
        const double step = steps > 0 ? turn * sweep / steps : 0.0;
        const auto makeBend = [&](std::vector<Position>& points, int origin, int direction, double radius)
        {
            const auto& endpoint = points[origin];
            const auto& inner = points[origin - direction];
            const double x = static_cast<double>(endpoint.x) - inner.x;
            const double y = static_cast<double>(endpoint.y) - inner.y;
            const double z = static_cast<double>(endpoint.z) - inner.z;
            const double along = (x * dx + y * dy + z * dz) / distance;
            const double lateral = x * nx + y * ny + z * nz;
            const double angle = std::atan2(lateral, along);
            // Intersections of adjacent tangents keep the first and last edges
            // parallel to the exact entry and launch directions, even for one step.
            const double halfEdge = radius * std::tan(std::abs(step) * 0.5);
            double u = 0, v = 0;
            for (int i = 0; i <= steps; ++i)
            {
                const double a = angle + i * step;
                const double edge = i == 0 || i == steps ? halfEdge : 2 * halfEdge;
                u += edge * std::cos(a) / distance;
                v += edge * std::sin(a);
                const int index = origin + direction * (i + 1);
                Position point{static_cast<float>(endpoint.x + dx * u + nx * v),
                    static_cast<float>(endpoint.y + dy * u + ny * v),
                    static_cast<float>(endpoint.z + dz * u + nz * v)};
                if (!point.IsFinite() || point == points[index - direction]) return false;
                points[index] = point;
            }
            return true;
        };

        std::vector<Segment> result;
        result.reserve(settings.segmentCount);
        double cursor = 0;
        for (int segmentIndex = 0; segmentIndex < settings.segmentCount; ++segmentIndex)
        {
            const int remainingSegments = settings.segmentCount - segmentIndex - 1;
            const double low = (std::max)(minLength, remainingLength - remainingSegments * maxLength);
            const double high = (std::min)(maxLength, remainingLength - remainingSegments * minLength);
            const double length = remainingSegments == 0 ? remainingLength : low + nextRandom() * (high - low);
            const bool gapBefore = segmentIndex > 0 && gapMask[segmentIndex - 1];
            const bool gapAfter = remainingSegments > 0 && gapMask[segmentIndex];
            const double startOffset = gapBefore ? gapOffset : 0.0;
            const double endOffset = gapAfter ? -gapOffset : 0.0;
            Segment segment;
            segment.startBendPoints = gapBefore ? bendPoints : 0;
            segment.endBendPoints = gapAfter ? bendPoints : 0;
            const int first = segment.startBendPoints;
            const int last = first + settings.samplesPerSegment - 1;
            segment.points.resize(last + 1 + segment.endBendPoints);
            for (int sampleIndex = 0; sampleIndex < settings.samplesPerSegment; ++sampleIndex)
            {
                const double t = static_cast<double>(sampleIndex) / (settings.samplesPerSegment - 1);
                const double along = (cursor + length * t) / distance;
                const double bend = settings.endBend * length * 4 * t * (1 - t) * (1 - 2 * t);
                const double blend = t * t * (3 - 2 * t);
                const double lateral = bend + startOffset + (endOffset - startOffset) * blend;
                Position point{static_cast<float>(start.x + dx * along + nx * lateral),
                    static_cast<float>(start.y + dy * along + ny * lateral),
                    static_cast<float>(start.z + dz * along + nz * lateral)};
                if (!point.IsFinite() || (sampleIndex > 0 && point == segment.points[first + sampleIndex - 1]))
                {
                    return false;
                }

                segment.points[first + sampleIndex] = point;
            }
            const double radius = (std::min)(gapRadius, length * 0.25);
            if (segment.startBendPoints && !makeBend(segment.points, first, -1, radius)) return false;
            if (segment.endBendPoints && !makeBend(segment.points, last, 1, radius)) return false;
            result.push_back(std::move(segment));
            remainingLength -= length;
            cursor += length;
            if (remainingSegments > 0)
            {
                cursor += gapMask[segmentIndex] ? gapAdvance : -settings.overlap;
            }
        }
        result.front().points.front() = start;
        result.back().points.back() = end;
        output = std::move(result);
        return true;
    }

    inline bool GenerateConnections(
        const std::vector<StarGeneration::Star>& stars, const Settings& settings, std::vector<Connection>& output)
    {
        if (!StarGeneration::IsValid(stars) || !settings.IsValid())
        {
            return false;
        }

        std::set<std::pair<std::size_t, std::size_t>> edges;
        for (std::size_t starIndex = 0; starIndex < stars.size(); ++starIndex)
        {
            for (auto targetIndex : stars[starIndex].connections)
            {
                edges.emplace(std::minmax(starIndex, targetIndex));
            }
        }

        std::mt19937 random(settings.seed);
        std::vector<Connection> connections;
        connections.reserve(edges.size());
        for (const auto& [sourceIndex, targetIndex] : edges)
        {
            Connection connection{sourceIndex, targetIndex, {}};
            auto connectionSettings = settings;
            connectionSettings.seed = random();
            if (!Generate(
                    stars[sourceIndex].position, stars[targetIndex].position, connectionSettings, connection.segments))
            {
                return false;
            }

            connections.push_back(std::move(connection));
        }

        output = std::move(connections);
        return true;
    }
}
