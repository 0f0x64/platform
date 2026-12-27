#pragma once
#include <vector>
#include "../gApi.h"
#include "../object.h"

namespace Weapons 
{
	enum class WeaponType {
		Sword,
		Bow
	};

	struct ArrowEntity {
		float4 startPosition;
		float4 position;
		float4 direction;
		float charge = 0.0f;
		XMMATRIX rotation = XMMatrixIdentity();
	};

	// Компонент оружия, который вешается на героя
	struct WeaponComponent {
		WeaponType activeWeapon = WeaponType::Sword;
		float targetFov = 110.0f;

		// Состояния действий
		bool aiming = false;
		bool blocking = false;
		bool attackingMelee = false;

		// Параметры лука
		float bowCharge = 0.0f;
		float arrowSpeed = 25.0f;
		float arrowMaxDistance = 100.0f;
		std::vector<ArrowEntity> arrows;

		// Параметры меча (заготовка под будущие комбо и рывки)
		float meleeCooldown = 0.0f;
		float meleeAttackDuration = 0.35f; // длительность взмаха
		float meleeRange = 3.5f;
		float meleeRadius = 1.2f;
		float meleeDamage = 35.0f;
		int comboStep = 0;                 // задел на серию ударов (0, 1, 2...)
		// XMVECTOR dashTargetPos;         // задел на рывок к врагу в будущем

		// Меши оружия
		Object::MeshInstance bowMesh;
		Object::MeshInstance shieldMesh;
		Object::MeshInstance swordMesh;    // сюда потом привяжете glb меча
		Object::MeshInstance arrowMesh;

		// Звук тетивы
		IXAudio2SourceVoice* bowstringVoice = nullptr;
	};
}
