#pragma once
#include "weaponTypes.h"

namespace Weapons {

    // Вспомогательная матрица поворота оружия в руках за камерой
    inline XMMATRIX CalcHandItemMatrix(const XMMATRIX& heroModel, const XMMATRIX& currentItemModel, float pitch, float skeletonYaw, float lerpFactor) {
        XMMATRIX lookRot = XMMatrixRotationRollPitchYaw(pitch, -skeletonYaw, 0.0f);
        XMMATRIX targetMatrix = lookRot * heroModel;
        return LerpMatrix(currentItemModel, targetMatrix, lerpFactor);
    }

    struct WeaponSystem {

        // 1. Переключение по 1 и 2 + управление FOV
        void UpdateWeaponSwitch(WeaponComponent& w, Object::MeshInstance& heroMesh, float& currentFov) {
            if (GetAsyncKeyState('1') & 0x8000) {
                SwitchTo(w, heroMesh, currentFov, WeaponType::Sword);
            }
            else if (GetAsyncKeyState('2') & 0x8000) {
                SwitchTo(w, heroMesh, currentFov, WeaponType::Bow);
            }
        }

        void SwitchTo(WeaponComponent& w, Object::MeshInstance& heroMesh, float& currentFov, WeaponType newType) {
            if (w.activeWeapon == newType) return;

            // Сбрасываем активное натяжение лука при смене
            if (w.aiming) {
                w.aiming = false;
                ConstBuf::interp::DeleteExistingTween(w.bowCharge);
                w.bowCharge = 0.0f;
                heroMesh.StopAnimation(9);
            }

            w.activeWeapon = newType;
            w.targetFov = (newType == WeaponType::Bow) ? 60.0f : 110.0f;
            ConstBuf::interp::Animate(currentFov, w.targetFov, 0.4f, ConstBuf::interp::Curve::EaseOutExpo);
        }

        // 2. Щит (ПКМ) — работает поверх любого оружия, FOV не трогает
        void UpdateDefense(WeaponComponent& w, Object::MeshInstance& heroMesh, bool isRMBPressed) {
            if (isRMBPressed) {
                if (!w.blocking) {
                    // Если натягивали лук — прерываем выстрел щитом
                    if (w.aiming) {
                        w.aiming = false;
                        ConstBuf::interp::DeleteExistingTween(w.bowCharge);
                        w.bowCharge = 0.0f;
                        heroMesh.StopAnimation(9);
                    }
                    w.blocking = true;
                    heroMesh.PlayAnimation(11);
                    heroMesh.PlayAnimation(12);
                }
            }
            else if (w.blocking) {
                w.blocking = false;
                heroMesh.StopAnimation(11);
                heroMesh.StopAnimation(12);
            }
        }

        // 3. Атака (ЛКМ) — ветвление между Луком и Мечом
        void UpdateAttack(
            WeaponComponent& w,
            Object::MeshInstance& heroMesh,
            Enemies::EnemySystem& enemySystem,
            XMVECTOR heroPos,
            XMVECTOR heroUp,
            float4 camPos,
            float4 camForward,
            bool isLMBPressed,
            float deltaTime)
        {
            if (w.bowstringVoice) {
                dx11::Audio::SetVolume(w.bowstringVoice, w.bowCharge);
            }

            if (w.meleeCooldown > 0.0f) {
                w.meleeCooldown = max(0.0f, w.meleeCooldown - deltaTime);
                if (w.meleeCooldown == 0.0f) w.attackingMelee = false;
            }

            if (w.blocking) return;

            if (w.activeWeapon == WeaponType::Bow) {
                ProcessBowAttack(w, heroMesh, heroPos, heroUp, camPos, camForward, isLMBPressed);
            }
            else if (w.activeWeapon == WeaponType::Sword) {
                ProcessSwordAttack(w, heroMesh, enemySystem, heroPos, camPos, camForward, isLMBPressed);
            }
        }

        // --- ЛОГИКА ЛУКА (без изменения FOV) ---
        void ProcessBowAttack(
            WeaponComponent& w,
            Object::MeshInstance& heroMesh,
            XMVECTOR heroPos,
            XMVECTOR heroUp,
            float4 camPos,
            float4 camForward,
            bool isLMBPressed)
        {
            if (isLMBPressed) {
                if (!w.aiming) {
                    w.aiming = true;
                    dx11::Audio::Play("Bow_draw", false, 1.0f);
                    ConstBuf::interp::Animate(w.bowCharge, 1.0f, 1.5f);
                    heroMesh.PlayAnimation(9);
                }
            }
            else if (w.aiming) {
                w.aiming = false;
                heroMesh.StopAnimation(9);

                if (w.bowCharge >= 0.35f) {
                    dx11::Audio::Play("Bow_shoot", false, 1.0f);
                    heroMesh.PlayAnimation(10, 0.1f);

                    collision::RayInfo ray(camPos, camForward * w.arrowMaxDistance, collision::CollisionGroup::Player, true);
                    collision::RaycastResult result = collision::Raycast(ray);

                    float4 hPos = V2F(heroPos);
                    float4 direction = result.hit ? normalize(result.position - hPos) : camForward;

                    XMVECTOR Forward = XMVector3Normalize(F2V(direction));
                    XMVECTOR Right = XMVector3Normalize(XMVector3Cross(heroUp, Forward));
                    XMVECTOR Up = XMVector3Cross(Forward, Right);

                    XMMATRIX arrowRotation(Right, Up, Forward, XMVectorSet(0, 0, 0, 1));
                    arrowRotation = XMMatrixRotationX(-PI / 2) * arrowRotation;

                    w.arrows.push_back({ hPos, hPos, direction, w.bowCharge, arrowRotation });
                }

                ConstBuf::interp::DeleteExistingTween(w.bowCharge);
                w.bowCharge = 0.0f;
            }
        }

        // --- ШАБЛОН АТАКИ МЕЧОМ ---
        void ProcessSwordAttack(
            WeaponComponent& w,
            Object::MeshInstance& heroMesh,
            Enemies::EnemySystem& enemySystem,
            XMVECTOR heroPos,
            float4 camPos,
            float4 camForward,
            bool isLMBPressed)
        {
            // Триггер одиночного нажатия ЛКМ (не зажатия)
            static bool prevLMB = false;
            bool justClicked = isLMBPressed && !prevLMB;
            prevLMB = isLMBPressed;

            if (!justClicked || w.meleeCooldown > 0.0f) return;

            w.attackingMelee = true;
            w.meleeCooldown = w.meleeAttackDuration;

            // [TODO: ЗВУК] Вставить звук взмаха мечом:
            // dx11::Audio::Play("Sword_swing", false, 1.0f);

            // [TODO: АНИМАЦИЯ] Вставить ID анимации удара (например, 14):
            // heroMesh.PlayAnimation(14, 0.1f);

            // Проверка попадания сферой перед персонажем в направлении взгляда камеры
            float4 origin = V2F(heroPos);
            float4 sweep = camForward * w.meleeRange;
            collision::SphereCastInfo swingCast(origin, sweep, w.meleeRadius, w.meleeRange, collision::CollisionGroup::Player, true);
            collision::RaycastResult hit = collision::Spherecast(swingCast);

            if (hit.hit) {
                Enemies::Enemy* enemy = enemySystem.FindByCollider(hit.collider);
                if (enemy && enemy->alive) {
                    enemy->TakeDamage(w.meleeDamage);
                    // [TODO: ЗВУК ПОПАДАНИЯ] dx11::Audio::Play("Sword_hit", false, 1.0f);
                    Log("Sword hit enemy, HP: " + std::to_string(enemy->health) + "\n");
                }
            }

            // Задел на комбо: w.comboStep = (w.comboStep + 1) % 3;
        }

        // 4. Полет стрел
        void UpdateArrows(WeaponComponent& w, Enemies::EnemySystem& enemySystem, float deltaTime) {
            for (auto it = w.arrows.begin(); it != w.arrows.end(); ) {
                ArrowEntity& arrow = *it;
                float4 step = arrow.direction * w.arrowSpeed * deltaTime;

                collision::SphereCastInfo ray(arrow.position, step, 0.25f, length(step), collision::CollisionGroup::Player, true);
                collision::RaycastResult result = collision::Spherecast(ray);

                if (result.hit) {
                    Enemies::Enemy* enemy = enemySystem.FindByCollider(result.collider);
                    if (enemy && enemy->alive) {
                        float damage = 20.0f + (70.0f - 20.0f) * arrow.charge;
                        enemy->TakeDamage(damage);
                    }
                    it = w.arrows.erase(it);
                }
                else if (length(arrow.position - arrow.startPosition) < w.arrowMaxDistance) {
                    arrow.position += step;
                    ++it;
                }
                else {
                    it = w.arrows.erase(it);
                }
            }
        }

        // 5. Отрисовка всего оружия в кадре
        void Render(WeaponComponent& w, const XMMATRIX& heroModel, XMVECTOR renderPos, float pitch, float skeletonYaw, float deltaTime) {
            // Отрисовка щита (приоритет при блоке)
            if (w.blocking) {
                w.shieldMesh.model = CalcHandItemMatrix(heroModel, w.shieldMesh.model, pitch, skeletonYaw, 0.4f);
                DrawMeshInstance(w.shieldMesh, renderPos, deltaTime);
            }
            // Отрисовка лука (показываем всегда, когда выбран лук и не поднят щит)
            else if (w.activeWeapon == WeaponType::Bow) {
                w.bowMesh.model = CalcHandItemMatrix(heroModel, w.bowMesh.model, pitch, skeletonYaw, 0.75f);
                if (w.aiming) w.bowMesh.PlayAnimation(0);
                else w.bowMesh.StopAnimation(0);
                DrawMeshInstance(w.bowMesh, renderPos, deltaTime);
            }
            // Отрисовка меча
            else if (w.activeWeapon == WeaponType::Sword) {
                if (w.swordMesh.asset && w.swordMesh.asset->loaded) {
                    w.swordMesh.model = CalcHandItemMatrix(heroModel, w.swordMesh.model, pitch, skeletonYaw, 0.75f);
                    // [TODO: АНИМАЦИЯ МЕЧА] if (w.attackingMelee) w.swordMesh.PlayAnimation(0);
                    DrawMeshInstance(w.swordMesh, renderPos, deltaTime);
                }
            }

            // Отрисовка летящих стрел
            for (ArrowEntity& arrow : w.arrows) {
                float4 p = arrow.position * 10000.f;
                Object::Mesh({
                .obj = &w.arrowMesh,
                .quality = 1,
                .xPos = (int)p.x, .yPos = (int)p.y, .zPos = (int)p.z,
                .brightness = 9, .tickness = 4, .stencil = switcher::on,
                .zoom = -75, .onLineOfs = 0, .jumpCharge = 100,
                .deltaTime = deltaTime, .model = &arrow.rotation
                    });
            }
        }
private:
    void DrawMeshInstance(Object::MeshInstance& meshInst, XMVECTOR renderPos, float deltaTime) {
        float4 position = V2F(renderPos) + GetUpVectorFromMatrix(meshInst.model) * 0.8f + GetLookVectorFromMatrix(meshInst.model) * 0.9f;
        float4 p = position * 10000.f;
        Object::Mesh({
        .obj = &meshInst,
        .quality = 1,
        .xPos = (int)p.x, .yPos = (int)p.y, .zPos = (int)p.z,
        .brightness = 9, .tickness = 4, .stencil = switcher::on,
        .zoom = -75, .onLineOfs = 0, .jumpCharge = 100,
        .deltaTime = deltaTime
            });
    }
};
}