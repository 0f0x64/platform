#pragma once

#include "enemySwarm.h"

namespace Enemies
{
    struct QueenConfig
    {
        float health = 350.0f;
        float radius = 1.8f;
        float patrolRadius = 2.0f;
        float patrolSpeed = 0.8f;
        float detectionRadius = 24.0f;      
        float spawnRadius = 5.5f;           // это и радиус спавна свиты вокруг королевы и радиус их полета вокруг
        float spawnInterval = 10.0f;        
        float swarmDetectionRadius = 72.0f; 
        std::size_t swarmsPerWave = 1;
        std::size_t minAttackerSize = 2;
        std::size_t maxAttackerSize = 3;
        std::size_t minEscortGroups = 3;
        std::size_t maxEscortGroups = 4;
        std::size_t minEscortSize = 5;
        std::size_t maxEscortSize = 7;

        bool IsValid() const
        {
            const float values[] = { health,          radius,      patrolRadius,  patrolSpeed,
                                    detectionRadius, spawnRadius, spawnInterval, swarmDetectionRadius };
            for (float value : values)
            {
                if (!std::isfinite(value) || value <= 0)
                {
                    return false;
                }
            }
            return swarmsPerWave > 0 && swarmsPerWave <= 32 && swarmDetectionRadius >= detectionRadius + spawnRadius &&
                minAttackerSize > 0 && maxAttackerSize >= minAttackerSize && minEscortGroups > 0 &&
                maxEscortGroups >= minEscortGroups && minEscortSize > 0 && maxEscortSize >= minEscortSize;
        }
    };

    struct EnemyQueen
    {
        QueenConfig config;
        float4 home{};
        float patrolTime = 0;
        float spawnTime = 0;
        float spawnAngle = 0;
        std::size_t targetEscortGroups = 0;

        bool IsPlayerInRange(const Enemy& enemy, collision::SphereCollider* player, const AliveCreation& hero) const
        {
            return player && player->isTouchable && hero.health > 0 &&
                length3(player->position - enemy.position) <= config.detectionRadius;
        }

        bool Update(Enemy& enemy, collision::SphereCollider* player, AliveCreation& hero, float deltaTime)
        {
            patrolTime = fmodf(patrolTime + deltaTime * config.patrolSpeed / config.patrolRadius, 6.28318531f);
            const float4 offset{ cosf(patrolTime), sinf(patrolTime * 2) * 0.25f, sinf(patrolTime), 0 };
            enemy.MoveTowards(home + offset * (config.patrolRadius * 0.9f), config.patrolSpeed, deltaTime);

            if (!IsPlayerInRange(enemy, player, hero))
            {
                spawnTime = config.spawnInterval;
                return false;
            }

            spawnTime -= deltaTime;
            if (spawnTime > 0)
            {
                return false;
            }
            spawnTime = config.spawnInterval;
            return true;
        }

        float4 NextSpawnPosition(float4 position)
        {
            spawnAngle = fmodf(spawnAngle + 2.39996323f, 6.28318531f);
            return position + float4{ cosf(spawnAngle), 0, sinf(spawnAngle), 0 } * config.spawnRadius;
        }
    };
}
