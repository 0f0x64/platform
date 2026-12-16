



// helper math

XMVECTOR F2V(float4 v)
{
	return XMVECTOR{ v.x,v.y,v.z,v.w };
}

float4 V2F(XMVECTOR v)
{
	return float4{ XMVectorGetX(v),XMVectorGetY(v), XMVectorGetZ(v), XMVectorGetW(v) };
}


XMVECTOR getRandVector4()
{
	return XMVECTOR{
		getRandFloat(),
		getRandFloat(),
		getRandFloat(),
		getRandFloat()
	};
}

#include "gApi.h"
#include "camera.h"
#include "cubemap.h"
#include "object.h"
#include "systems/lineGenerationAdapter.h"
#include "collision.h"
#include "ui/uiRuntime.h"
#if PLATFORM_UI_DEMO
#include "examples/ui/npcInteraction.h"
#endif


struct AliveCreation {
	float maxHealth = 100.0f;
	float health = 100.0f;

	virtual void TakeDamage(float damage) = 0;
};

#include "enemies/enemySystem.h"
#include "enemies/enemyRenderer.h"

struct inputController_ {
	
	struct {
		float yaw = 0.0f;
		float pitch = 0.0f;
		float sensitivity = 0.0015f;
		bool isInitialized = false;
		float skeletonYaw = 0.0f;

		void processInput()
		{
			RECT rect;
			GetWindowRect(hWnd, &rect);

			int centerX = rect.left + (rect.right - rect.left) / 2;
			int centerY = rect.top + (rect.bottom - rect.top) / 2;

			POINT currentPos;
			if (GetCursorPos(&currentPos))
			{
				if (!isInitialized)
				{
					SetCursorPos(centerX, centerY);
					isInitialized = true;
				}
				else
				{
					int deltaX = currentPos.x - centerX;
					int deltaY = currentPos.y - centerY;
					yaw -= (float)deltaX * sensitivity;
					pitch += (float)deltaY * sensitivity;

					float pitchLimit = DegreesToRadians(85);
					pitch = clamp(pitch, -pitchLimit, pitchLimit);

					SetCursorPos(centerX, centerY);
				}
			}
		}

		//XMMATRIX getLookMatrix(XMMATRIX rowMajorRot, XMVECTOR HeroRealUp, float deltaTime, float heroChangeDirSpeed)
		//{

		//	static float yawInner = yaw;

		//	float targetA = -::std::round(yaw / PI) * PI;// Разворот матрицы целиком на 180 градусов при переходе камеры через ноль

		//	yawInner = lerp(yawInner, targetA, pow(min(deltaTime * heroChangeDirSpeed, 1.), 1.5));
		//	XMMATRIX reverseRot = XMMatrixRotationAxis(HeroRealUp, yawInner);
		//	XMMATRIX result = XMMatrixMultiply(rowMajorRot, reverseRot);

		//	return result;
		//}

		float heroRotateAngleAnim = 0;
		float railTurnTime = 0.0f;
		XMVECTOR railTurnStart = XMQuaternionIdentity();

		XMMATRIX getLookMatrix(
			XMMATRIX rowMajorRot,
			XMVECTOR HeroRealUp,
			float deltaTime,
			float heroChangeDirSpeed,
			Object::MeshInstance& mesh,
			bool changedRailFrame = false,
			float forwardInputOnRail = 0.0f)
		{
			constexpr float railTurnDuration = 0.15f;
			static bool animStarted = false;
			static float yawInner = yaw;

			static float lastTargetA = yaw;
			if (changedRailFrame)
			{
				// A reversed rail changes local yaw by pi without the player turning.
				const float forwardLook = cosf(yaw);
				float facing = fabsf(forwardLook) > 0.05f ? forwardLook : forwardInputOnRail;
				if (fabsf(facing) <= 0.05f)
					facing = XMVectorGetX(XMVector3Dot(mesh.model.r[2], rowMajorRot.r[2]));
				yawInner = facing >= 0.0f ? 0.0f : PI;
				railTurnStart = XMQuaternionNormalize(XMQuaternionRotationMatrix(mesh.model));
				railTurnTime = railTurnDuration;
				lastTargetA = yawInner;
				if (animStarted) mesh.StopAnimation(7, 0);
				animStarted = false;
				heroRotateAngleAnim = 0.0f;
			}

			const float mouseDiff = atan2f(
				sinf(yaw - yawInner),
				cosf(yaw - yawInner));
			float diff = mouseDiff >= 0.0f ? -PI : PI;
			float targetA = yawInner + diff;

			// Разворот матрицы целиком на 180 градусов
			// при переходе камеры через ноль
			skeletonYaw = mouseDiff;

			static float diffStored = diff;
			static float frame = 0.0f;
			static float turnStartA = yaw;
			static float turnTargetA = yaw;
			static float turnLookStart = 0.0f;
			static float turnLookTarget = 0.0f;

			const float turnThreshold = XMConvertToRadians(110.0f);
			const int frames = 30;

			Object::MeshInstance::ClipPlayState& clip = mesh.playStates[7];

			if (fabs(mouseDiff) > turnThreshold && !animStarted)
			{
				animStarted = true;
				diffStored = diff;
				frame = 0.0f;
				turnStartA = yawInner;
				turnTargetA = targetA;
				lastTargetA = turnStartA;
				turnLookStart = mouseDiff;
				turnLookTarget = turnLookStart;

				mesh.PlayAnimation(7, 0);

				if (mouseDiff < 0)
					Log("right\n");

				if (mouseDiff >= 0)
					Log("left\n");

			}

			if (frame >= frames && animStarted)
			{
				animStarted = false;

				lastTargetA = turnTargetA;
				yawInner = turnTargetA;
				skeletonYaw = atan2f(
					sinf(yaw - yawInner),
					cosf(yaw - yawInner));
				mesh.SetLookAtEnabled(true);

				heroRotateAngleAnim = 0;

				mesh.StopAnimation(7, 0);
			}

			if (animStarted)
			{
				float progress = clamp(frame / static_cast<float>(frames), 0.0f, 1.0f);
				const float turnFr = progress * progress * (3.0f - 2.0f * progress);
				lastTargetA = turnStartA + (turnTargetA - turnStartA) * turnFr;

				const float desiredLook = atan2f(
					sinf(yaw - turnTargetA),
					cosf(yaw - turnTargetA));
				float lookDiff = desiredLook - turnLookStart;
				if (lookDiff > PI)
					lookDiff -= 2.0f * PI;
				else if (lookDiff < -PI)
					lookDiff += 2.0f * PI;
				turnLookTarget = turnLookStart + lookDiff;
				skeletonYaw = turnLookStart +
					(turnLookTarget - turnLookStart) * turnFr;

				float animationProgress = progress;
				if (turnTargetA < turnStartA)
					animationProgress = 1.0f - animationProgress;
				clip.currentTime = (1.0f - animationProgress) * clip.duration;
				heroRotateAngleAnim = PI * animationProgress;
				frame += 1.0f;

				if (frame >= static_cast<float>(frames))
				{
					animStarted = false;
					lastTargetA = turnTargetA;
					yawInner = turnTargetA;
					skeletonYaw = atan2f(
						sinf(yaw - yawInner),
						cosf(yaw - yawInner));
					mesh.StopAnimation(7, 0);
				}
			}


			XMMATRIX reverseRot = XMMatrixRotationAxis(HeroRealUp, lastTargetA);

			XMMATRIX result = XMMatrixMultiply(rowMajorRot, reverseRot);
			if (railTurnTime > 0.0f)
			{
				const float t = 1.0f - railTurnTime / railTurnDuration;
				const XMVECTOR target = XMQuaternionNormalize(XMQuaternionRotationMatrix(result));
				const XMVECTOR rotation = XMQuaternionSlerp(railTurnStart, target, t * t * (3.0f - 2.0f * t));
				const XMVECTOR position = result.r[3];
				result = XMMatrixRotationQuaternion(rotation);
				result.r[3] = position;
				const XMVECTOR viewHeading = rowMajorRot.r[2] * cosf(yaw) - rowMajorRot.r[0] * sinf(yaw);
				skeletonYaw = atan2f(-XMVectorGetX(XMVector3Dot(viewHeading, result.r[0])),
					XMVectorGetX(XMVector3Dot(viewHeading, result.r[2])));
				railTurnTime = max(0.0f, railTurnTime - deltaTime);
			}
			mesh.SetLookAtYaw(skeletonYaw);
			mesh.SetLookAtPitch(pitch);
			mesh.SetLookAtEnabled(true);
			return result;
		}

	} mouse;

	bool isForwardPressed()
	{
		return GetAsyncKeyState('W');
	}

	bool isBackwardPressed()
	{
		return GetAsyncKeyState('S');
	}

	bool isRightPressed()
	{
		return GetAsyncKeyState('D');
	}

	bool isLeftPressed()
	{
		return GetAsyncKeyState('A');
	}

	bool isShiftPressed()
	{
		return GetAsyncKeyState(VK_LSHIFT);
	}

	bool isLMBPressed()
	{
		return GetAsyncKeyState(VK_LBUTTON);
	}

	bool isRMBPressed()
	{
		return GetAsyncKeyState(VK_RBUTTON);
	}

	bool jumpKeyIsDown = false;
	double jumpKeyDownTime = 0.0;
	double jumpKeyUpTime = 0.0;

	bool isJumpPressed()
	{
		return GetAsyncKeyState(VK_SPACE);
	}

};

inputController_ inputController;


bool cameraFirstFrame = true;
float fov = 110;

struct hero_ : AliveCreation {

	Object::MeshInstance mesh = Object::MeshInstance();
	Object::MeshInstance bowMesh = Object::MeshInstance();
	Object::MeshInstance shieldMesh = Object::MeshInstance();
	Object::MeshInstance arrowMesh = Object::MeshInstance();
	
	//
	collision::SphereCollider* collider = []()
		{
			collision::SphereCollider* c = collision::CreateSphereCollider();
			c->radius = 0.65f;
			c->collisionGroup = collision::CollisionGroup::Player;
			return c;
		}();

	float maxHealth = 100.0f;
	float health = 100.0f;

	float invulnerabilityTimer = 0.0f;

	bool dead = false;
	bool victory = false; //флаг состояния победы
	//

	XMVECTOR pos = { 0.0f, 0.0f, 0.0f, 1.0f };
	XMVECTOR posOnLine = { 0.0f, 0.0f, 0.0f, 1.0f };
	XMVECTOR forwardVector = { 0.0f, 0.0f, 1.0f, 0.0f };
	XMVECTOR upVector = { 0.0f, 1.0f, 0.0f, 0.0f };
	XMVECTOR rightVector = { 1.0f, 0.0f, 0.0f, 0.0f };
	XMVECTOR lineTangent = { 0.0f, 0.0f, 1.0f, 0.0f };
	XMVECTOR landingUp = { 0.0f, 1.0f, 0.0f, 0.0f };
	int landingUpLine = -1;

	float startAirDistance = 0;
	int lineIndex = 0;
	float pointIndex = 0;
	int lastLineIndex = 1; //id for previous line
	int previousCrossingLine = -1;
	XMVECTOR railStepOffset = XMVectorZero();
	float railStepTimeLeft = 0.0f;
	XMVECTOR lastCrossingPosition = XMVectorZero();
	bool fellOffLine = false; // флаг для схода с линии(возможно railendfligth можно юзать)

	float speedFactor = 1;
	float speed = 0;
	float accel = 4;
	float maxSpeed = 15;
	float autoBrake = 0.95;

	float axisAngle = 0;
	float axisAngleSpeed = 0;
	float axisAngleAccel = 10;
	float maxAxisAngleSpeed = 4;
	float autoBrakeAxis = 0.4;

	float changeDirSpeed = 10;

	bool jump = false;
	float jumpHeight = 0;
	float jumpStartImpulse = 6.f;
	float jumpLandingTreshold = .01f;
	float jumpDeAccel = .98;
	
	float airProgress = 0;
	
	float yOffset = .5*1000.;

	float chargeTimer = 0.0f;
	bool isCharging = false;
	float jumpChargeProgress = 1;
	float lastJumpAmpPercent = 1;
	float jumpProgress = 1;

	float landingTimer = 0;
	float landingCoef = 0;

	float fracPointIndex = 0;

	struct {
		bool mode = true;
		float progress = 0.0f;
		float acceleratedT = 0;
		float speed = .175f;
	} gravity;

	float airSpeedAmp = 1.f;

	static constexpr float RailCaptureMinRadius = 2.0f;
	float railCaptureRadiusScale = 1.2f;
	float railAttractionSpeed = 1.32f;
	static constexpr float RailStepDistance = 2.5f;
	static constexpr float RailStepDuration = 0.22f;
	static constexpr float RailEndMinSpeedRatio = 0.4f;
	static constexpr float RailEndBrakeDuration = 2.0f;
	static constexpr float RailEndFlightDuration = 4.0f;
	static constexpr float RailEndTurnDegreesPerSecond = 5.0f;
	static constexpr float RailGeometryEpsilon = 0.000001f;
	static constexpr float RailGeometryEpsilonSq = 0.000000000001f;
	static constexpr float RailTargetScoreTolerance = 0.0001f;
	static constexpr float RailForwardTolerance = 0.0001f;
	static constexpr float RailCaptureConeCotangentSq = 3.0f;
	static constexpr float RailCaptureMinAlignment = 0.5f;
	static constexpr int RailCaptureSearchIterations = 20;

	bool railEndBraking = false;
	float railEndBrakeTime = 0.0f;
	float railEndBrakeSpeed = 0.0f;
	float railEndFlightTime = 0.0f;
	float railEndStepConsumed = 0.0f;
	int jumpSourceLine = -1;
	XMVECTOR jumpForwardVelocity = XMVectorZero();
	bool railEndFlight = false;
	int railEndTargetLine = -1;
	XMVECTOR departureVelocity = XMVectorZero();

	bool firstRun = true;
	bool respawnInProgress = true;

	bool isDashing = false;
	bool prevIsDashing = false;
	float dashLineAccel = 30;
	float dashSlowing = dashLineAccel * 2;
	float dashAirAcces = 20;
	float airDashCharge = true;

	void ProcessDash(const XMMATRIX& camMatrix)
	{
		isDashing = inputController.isShiftPressed();

		if (!isDashing && prevIsDashing) {
			XMVECTOR dashVector = XMVECTOR();

			if (!gravity.mode) {
				bool sideButtonPressed = false;

				if (inputController.isRightPressed())
				{
					dashVector = rightVector * sign(speedFactor);

					sideButtonPressed = true;
				}
				else if (inputController.isLeftPressed())
				{
					dashVector = -rightVector * sign(speedFactor);

					sideButtonPressed = true;
				}

				if (sideButtonPressed) {
					if (inputController.isForwardPressed() && sign(speed) == -1.0f * sign(speedFactor))
					{
						dashVector += forwardVector * sign(speedFactor);
					}
					else if (inputController.isBackwardPressed() && sign(speed) == sign(speedFactor))
					{
						dashVector -= forwardVector * sign(speedFactor);
					}
					else {
						dashVector += forwardVector * sign(speed);
					}

					dashVector = XMVector3Normalize(dashVector);

					railStepTimeLeft = 0.0f;
					jump = true;
					jumpSourceLine = lineIndex;
					landingUpLine = -1;
					railEndBraking = false;
					gravity.mode = true;
					gravity.progress = 0.0f;
					axisAngleSpeed = 0.0f;
					departureVelocity = XMVECTOR();

					// The airborne model can turn toward a rail without redirecting flight momentum.
					jumpForwardVelocity = dashVector * dashAirAcces;
				}
				else {
					if (inputController.isForwardPressed())
					{
						speed = dashLineAccel * sign(speedFactor);
					}
					else if (inputController.isBackwardPressed())
					{
						speed = -dashLineAccel * sign(speedFactor);
					}
				}
			}
			else if (airDashCharge) {
				airDashCharge = false;

				if (inputController.isRightPressed())
				{
					dashVector = F2V(GetRightVectorFromMatrix(camMatrix));
				}
				else if (inputController.isLeftPressed())
				{
					dashVector = -F2V(GetRightVectorFromMatrix(camMatrix));
				}

				if (inputController.isForwardPressed())
				{
					dashVector += F2V(GetLookVectorFromMatrix(camMatrix));
				}
				else if (inputController.isBackwardPressed())
				{
					dashVector -= F2V(GetLookVectorFromMatrix(camMatrix));
				}

				dashVector = XMVector3Normalize(dashVector);

				railStepTimeLeft = 0.0f;
				jump = true;
				jumpSourceLine = lineIndex;
				landingUpLine = -1;
				railEndBraking = false;
				gravity.mode = true;
				gravity.progress = 0.0f;
				axisAngleSpeed = 0.0f;

				// The airborne model can turn toward a rail without redirecting flight momentum.
				jumpForwardVelocity = dashVector * dashAirAcces;
			}

		}

		prevIsDashing = isDashing;
	}
		
	void SpreadLandingUpVector(int lineIndex, int landingPointIdx, XMVECTOR correctLandingUp)
	{
		auto& line = Object::starLineList.line[lineIndex];
		if (line.pointCount < 2) return;

		int maxIdx = line.pointCount - 1;
		landingPointIdx = clamp(landingPointIdx, 0, maxIdx);

		// 1. Предрасчет тангенсов (направлений) для всех точек
		::std::vector<XMVECTOR> tangents(line.pointCount);
		for (int i = 0; i <= maxIdx; ++i)
		{
			XMVECTOR pCurr = F2V(line.point[i]);
			XMVECTOR pNext = F2V(line.point[i == maxIdx ? maxIdx - 1 : i + 1]);
			XMVECTOR t = (i == maxIdx) ? XMVectorSubtract(pCurr, pNext) : XMVectorSubtract(pNext, pCurr);

			if (XMVector3Equal(XMVector3LengthSq(t), XMVectorZero())) {
				tangents[i] = (i > 0) ? tangents[i - 1] : XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
			}
			else {
				tangents[i] = XMVector3Normalize(t);
			}
		}

		// Лямбда для кратчайшего поворота между СОСЕДНИМИ сегментами
		auto getRotationBetweenVectors = [](XMVECTOR vFrom, XMVECTOR vTo) -> XMVECTOR
			{
				float dotProd = clamp(XMVectorGetX(XMVector3Dot(vFrom, vTo)), -1.0f, 1.0f);
				if (dotProd > 0.9999f) return XMQuaternionIdentity();

				XMVECTOR crossAxis = XMVector3Cross(vFrom, vTo);
				float s = sqrtf((1.0f + dotProd) * 2.0f);
				float invS = 1.0f / s;
				return XMVectorSet(
					XMVectorGetX(crossAxis) * invS,
					XMVectorGetY(crossAxis) * invS,
					XMVectorGetZ(crossAxis) * invS,
					s * 0.5f
				);
			};

		// 2. Инициализируем точку приземления вашим вектором
		XMVECTOR landingTangent = tangents[landingPointIdx];
		XMVECTOR lastUp = XMVector3Normalize(correctLandingUp);

		// Строгая ортогонализация под тангенс в точке приземления
		lastUp = XMVector3Normalize(XMVectorSubtract(lastUp, landingTangent * XMVectorGetX(XMVector3Dot(lastUp, landingTangent))));
		line.upVector[landingPointIdx] = V2F(lastUp);

		// 3. Распространяем вектор ВПРАВО (минимальный поворот от соседа к соседу)
		XMVECTOR currentUp = lastUp;
		for (int i = landingPointIdx + 1; i <= maxIdx; ++i)
		{
			XMVECTOR rot = getRotationBetweenVectors(tangents[i - 1], tangents[i]);
			currentUp = XMVector3Normalize(XMVector3Rotate(currentUp, rot));

			// Коррекция накопления погрешности float
			currentUp = XMVector3Normalize(XMVectorSubtract(currentUp, tangents[i] * XMVectorGetX(XMVector3Dot(currentUp, tangents[i]))));
			line.upVector[i] = V2F(currentUp);
		}

		// 4. Распространяем вектор ВЛЕВО (минимальный поворот от соседа к соседу)
		currentUp = lastUp;
		for (int i = landingPointIdx - 1; i >= 0; --i)
		{
			XMVECTOR rot = getRotationBetweenVectors(tangents[i + 1], tangents[i]);
			currentUp = XMVector3Normalize(XMVector3Rotate(currentUp, rot));

			// Коррекция накопления погрешности float
			currentUp = XMVector3Normalize(XMVectorSubtract(currentUp, tangents[i] * XMVectorGetX(XMVector3Dot(currentUp, tangents[i]))));
			line.upVector[i] = V2F(currentUp);
		}
	}

	XMVECTOR CalculateAndSpreadLandingUp(XMVECTOR startPos, XMVECTOR endPos, int lineIdx, int pointIdx)
	{
		const auto& targetLine = Object::starLineList.line[lineIdx];
		int maxPointIdx = targetLine.pointCount - 1;

		int currIdx = clamp(pointIdx, 0, maxPointIdx - 1);
		int nextIdx = currIdx + 1;

		XMVECTOR pCurrentVertex = F2V(targetLine.point[currIdx]);
		XMVECTOR pNextVertex = F2V(targetLine.point[nextIdx]);

		XMVECTOR segmentTangent = XMVector3Normalize(XMVectorSubtract(pNextVertex, pCurrentVertex));
		if (XMVector3Equal(segmentTangent, XMVectorZero())) {
			segmentTangent = XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
		}

		// ====================================================================
		// ГИБРИДНОЕ ПЛАВНОЕ СМЕШИВАНИЕ (ПЛАВНЫЙ СДВИГ БАЗИСА ПРИ КАСАНИИ)
		// ====================================================================

		// 1. Считаем чистый геометрический вектор от линии к игроку
		XMVECTOR lineToFeet = XMVectorSubtract(startPos, endPos);
		float currentDistance = XMVectorGetX(XMVector3Length(lineToFeet));
		XMVECTOR upReference = upVector;
		XMVECTOR lineToHero = lineToFeet;
		if (!respawnInProgress)
		{
			const float bodyCenterOffset = yOffset / 1000.0f;
			const XMVECTOR railUp = upVector - segmentTangent * XMVectorGetX(XMVector3Dot(upVector, segmentTangent));
			const float feetOffset = XMVectorGetX(XMVector3Dot(lineToFeet, railUp));
			const float bodyOffset = bodyCenterOffset * XMVectorGetX(XMVector3LengthSq(railUp));
			// Keep the approaching side as attraction pulls the feet across the body-center threshold.
			if (landingUpLine == lineIdx && fabsf(feetOffset) <= bodyOffset)
				upReference = landingUp;
			lineToHero += upReference * bodyCenterOffset;
		}
		XMVECTOR geomLandingUp = XMVector3Normalize(lineToHero);
		if (XMVectorGetX(XMVector3LengthSq(lineToHero)) < 0.000001f)
			geomLandingUp = upReference;

		const float START_STABILIZE_DIST = 2.5f; // На этой дистанции начинаем подмешивать upVector героя
		const float END_STABILIZE_DIST = 0.1f;   // На этой дистанции полностью переходим на upVector героя

		// Вычисляем коэффициент смешивания tBlend (от 0.0 до 1.0)
		// 0.0 — далеко (чистая геометрия дельты), 1.0 — вплотную (чистый апвектор героя)
		float tBlend = (START_STABILIZE_DIST - currentDistance) / (START_STABILIZE_DIST - END_STABILIZE_DIST);
		tBlend = clamp(tBlend, 0.0f, 1.0f);

		// Делаем кривую смешивания более мягкой у краев
		tBlend = tBlend * tBlend * (3.0f - 2.0f * tBlend);

		// 3. Смешиваем геометрический вектор с апвектором героя
		// Перед смешиванием проверяем полярность, чтобы Lerp не пошел через ноль при переворотах
		XMVECTOR targetHeroUp = upReference;
		if (XMVectorGetX(XMVector3Dot(geomLandingUp, targetHeroUp)) < 0.0f) {
			targetHeroUp = XMVectorNegate(targetHeroUp);
		}

		// Линейно интерполируем целевой вектор приземления
		XMVECTOR mixedLandingUp = XMVectorLerp(geomLandingUp, targetHeroUp, tBlend);

		// 4. Финальная ортогонализация Грэма-Шмидта относительно тангенса отрезка
		XMVECTOR landingProjection = XMVector3Dot(mixedLandingUp, segmentTangent);
		XMVECTOR cleanLandingUp = XMVectorSubtract(mixedLandingUp, XMVectorMultiply(segmentTangent, landingProjection));

		// Защита от деления на ноль
		if (XMVector3Less(XMVector3LengthEst(cleanLandingUp), XMVectorSet(0.001f, 0.001f, 0.001f, 0.001f)))
		{
			XMVECTOR defaultWorldUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
			if (fabsf(XMVectorGetX(XMVector3Dot(segmentTangent, defaultWorldUp))) > 0.99f) {
				defaultWorldUp = XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
			}
			cleanLandingUp = XMVector3Normalize(XMVector3Cross(segmentTangent, XMVector3Normalize(XMVector3Cross(defaultWorldUp, segmentTangent))));
		}

		XMVECTOR finalLandingUp = XMVector3Normalize(cleanLandingUp);

		// Запускаем волну распространения по ломаной линии
		SpreadLandingUpVector(lineIdx, currIdx, finalLandingUp);
		landingUpLine = lineIdx;

		return finalLandingUp;
	}
	
	float4 projectPointToLine(float4 pos, float4 p1, float4 p2) {
		// 1. Считаем вектор линии (p2 - p1) только по 3D осям (XYZ)
		float lineX = p2.x - p1.x;
		float lineY = p2.y - p1.y;
		float lineZ = p2.z - p1.z;

		// 2. Считаем вектор от начала линии к точке pos (pos - p1)
		float posX = pos.x - p1.x;
		float posY = pos.y - p1.y;
		float posZ = pos.z - p1.z;

		// 3. Скалярное произведение (Dot Product) векторов на плоскости XYZ
		float dotProduct = posX * lineX + posY * lineY + posZ * lineZ;

		// 4. Квадрат длины отрезка линии (X^2 + Y^2 + Z^2)
		float lineLengthSq = lineX * lineX + lineY * lineY + lineZ * lineZ;

		// Защита от деления на ноль (если closestPoint и closestPoint2 совпали)
		if (lineLengthSq < 1e-6f) {
			return p1;
		}

		// 5. Вычисляем фактор проекции t
		float t = dotProduct / lineLengthSq;

		// ЕСЛИ ВАМ НУЖЕН ОТРЕЗОК (ограничить точку строго МЕЖДУ closestPoint и closestPoint2):
		// Раскомментируйте строчку ниже, чтобы точка не улетала в бесконечность за пределы рельса
		 t = ::std::clamp(t, 0.0f, 1.0f);
		 fracPointIndex = t;
		// 6. Формируем финальную 3D-точку: p1 + lineVec * t
		float4 result;
		result.x = p1.x + lineX * t;
		result.y = p1.y + lineY * t;
		result.z = p1.z + lineZ * t;
		result.w = .0f; // Гарантируем, что это корректная точка в 3D пространстве

		return result;
	}

	struct RailTargetScore
	{
		float missDistanceSq;
		float alignment;
		float forwardDistance;

		bool IsBetterThan(const RailTargetScore& other) const
		{
			if (missDistanceSq < other.missDistanceSq - RailTargetScoreTolerance) return true;
			if (fabsf(missDistanceSq - other.missDistanceSq) >= RailTargetScoreTolerance) return false;
			if (alignment > other.alignment + RailTargetScoreTolerance) return true;
			return fabsf(alignment - other.alignment) < RailTargetScoreTolerance && forwardDistance < other.forwardDistance;
		}
	};

	struct RailLandingPoint
	{
		float pointIndex = -1.0f;
		float distanceSq = 1e30f;
		float alongPosition = 0.0f;
		XMVECTOR position = XMVectorZero();
		XMVECTOR tangent = XMVectorZero();
		bool touching = false;
		bool inFlightPlane = false;

		bool IsBetterThan(const RailLandingPoint& other) const
		{
			if (other.pointIndex < 0.0f) return true;
			if (touching != other.touching) return touching;
			if (inFlightPlane != other.inFlightPlane) return inFlightPlane;
			return distanceSq < other.distanceSq;
		}
	};

	struct RailCaptureHit
	{
		int lineIndex = -1;
		float pointIndex = 0.0f;
		float time = 1.0f;
		float distanceSq = 0.0f;
		XMVECTOR position = XMVectorZero();
	};

	float GetRailContactRadius() const
	{
		return collider ? collider->radius : 0.65f;
	}

	static float FindClosestRailApproachTime(XMVECTOR travel, float travelLengthSq,
		XMVECTOR segment, float segmentLengthSq, XMVECTOR offset)
	{
		float travelAlongSegment = XMVectorGetX(XMVector3Dot(travel, segment));
		float travelAlongOffset = XMVectorGetX(XMVector3Dot(travel, offset));
		float offsetAlongSegment = XMVectorGetX(XMVector3Dot(segment, offset));
		float denominator = travelLengthSq * segmentLengthSq - travelAlongSegment * travelAlongSegment;
		float time = denominator > 0.0f
			? clamp((travelAlongSegment * offsetAlongSegment - segmentLengthSq * travelAlongOffset) / denominator, 0.0f, 1.0f)
			: 0.0f;
		float projection = (travelAlongSegment * time + offsetAlongSegment) / segmentLengthSq;
		if (projection < 0.0f) time = clamp(-travelAlongOffset / travelLengthSq, 0.0f, 1.0f);
		else if (projection > 1.0f) time = clamp((travelAlongSegment - travelAlongOffset) / travelLengthSq, 0.0f, 1.0f);
		return time;
	}

	static bool TryFindRailCaptureTime(XMVECTOR travel, float travelLengthSq,
		XMVECTOR segment, float segmentLengthSq, XMVECTOR offset, float radiusSq, float& hitTime)
	{
		float closestTime = travelLengthSq > RailGeometryEpsilonSq
			? FindClosestRailApproachTime(travel, travelLengthSq, segment, segmentLengthSq, offset)
			: 0.0f;
		auto distanceAtTime = [&](float time) {
			XMVECTOR relative = offset + travel * time;
			float projection = clamp(XMVectorGetX(XMVector3Dot(relative, segment)) / segmentLengthSq, 0.0f, 1.0f);
			return XMVectorGetX(XMVector3LengthSq(relative - segment * projection));
		};
		if (distanceAtTime(1.0f) < distanceAtTime(closestTime)) closestTime = 1.0f;
		if (distanceAtTime(closestTime) > radiusSq) return false;
		hitTime = 0.0f;
		if (distanceAtTime(0.0f) <= radiusSq) return true;

		float low = 0.0f;
		float high = closestTime;
		for (int step = 0; step < RailCaptureSearchIterations; ++step)
		{
			float middle = (low + high) * 0.5f;
			if (distanceAtTime(middle) > radiusSq) low = middle;
			else high = middle;
		}
		hitTime = high;
		return true;
	}

	bool HasCloserRailProjection(int targetLine, XMVECTOR position, float distanceSq, float tolerance) const
	{
		const auto& line = Object::starLineList.line[targetLine];
		for (int i = 0; i + 1 < line.pointCount; ++i)
		{
			XMVECTOR start = F2V(line.point[i]);
			XMVECTOR segment = F2V(line.point[i + 1]) - start;
			float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
			if (lengthSq < RailGeometryEpsilonSq) continue;
			float fraction = clamp(XMVectorGetX(XMVector3Dot(position - start, segment)) / lengthSq, 0.0f, 1.0f);
			if (XMVectorGetX(XMVector3LengthSq(position - start - segment * fraction)) < distanceSq - tolerance)
				return true;
		}
		return false;
	}

	void ReleaseRailEndTarget()
	{
		railEndTargetLine = -1;
		landingUpLine = -1;
		gravity.progress = 0.0f;
		gravity.acceleratedT = 0.0f;
	}

	bool GetRailEnd(int sourceLine, bool movingForward, XMVECTOR& endpoint, XMVECTOR& tangent)
	{
		if (sourceLine < 0 || sourceLine >= Object::starLineList.lineCount) return false;
		const auto& line = Object::starLineList.line[sourceLine];
		int last = line.pointCount - 1;
		if (last < 1) return false;
		endpoint = F2V(line.point[movingForward ? last : 0]);
		for (int i = movingForward ? last - 1 : 0; i >= 0 && i < last; i += movingForward ? -1 : 1)
		{
			XMVECTOR segment = F2V(line.point[i + 1]) - F2V(line.point[i]);
			if (XMVectorGetX(XMVector3LengthSq(segment)) > RailGeometryEpsilonSq)
			{
				tangent = XMVector3Normalize(segment);
				return true;
			}
		}
		return false;
	}

	void BeginRailEndFlight(XMVECTOR tangent)
	{
		railStepTimeLeft = 0.0f;
		railEndFlight = true;
		railEndTargetLine = -1;
		landingUpLine = -1;
		railEndFlightTime = 0.0f;
		railEndStepConsumed = 0.0f;
		railEndBraking = false;
		jumpSourceLine = -1;
		if (gravity.mode) {
			departureVelocity = tangent * 0;
		}
		else {
			jumpForwardVelocity = XMVectorZero();
			departureVelocity = tangent * speed;
		}
		lineTangent = tangent;
		gravity.mode = true;
		gravity.progress = 0.0f;
		gravity.acceleratedT = 0.0f;
		jump = false;
		jumpHeight = 0.0f;
		isCharging = false;
		chargeTimer = 0.0f;
		jumpChargeProgress = 1.0f;
		lastJumpAmpPercent = 0.0f;
		jumpProgress = 0.0f;
		landingTimer = 0.0f;
	}

	bool TryStartRailEndFlightFromJump(XMVECTOR velocity, float deltaTime)
	{
		if (jumpSourceLine < 0 || fabsf(speed) <= maxSpeed * RailEndMinSpeedRatio) return false;
		XMVECTOR endpoint, tangent;
		if (!GetRailEnd(jumpSourceLine, speed > 0.0f, endpoint, tangent)) return false;
		XMVECTOR outward = tangent * sign(speed);
		XMVECTOR nextPos = pos + velocity * deltaTime;
		float startProjection = XMVectorGetX(XMVector3Dot(pos - endpoint, outward));
		float endProjection = XMVectorGetX(XMVector3Dot(nextPos - endpoint, outward));
		if (endProjection < 0.0f || endProjection <= startProjection) return false;
		float endDistanceSq = XMVectorGetX(XMVector3LengthSq(nextPos - endpoint));
		if (HasCloserRailProjection(jumpSourceLine, nextPos, endDistanceSq, 0.00001f)) return false;
		float jumpTime = clamp(-startProjection / (endProjection - startProjection), 0.0f, 1.0f) * deltaTime;
		pos += velocity * jumpTime;
		BeginRailEndFlight(tangent);
		railEndStepConsumed = jumpTime;
		return true;
	}

	void SteerRailEndFlight(float deltaTime, XMVECTOR cameraForward)
	{
		float flightSpeed = fabsf(speed);
		if (flightSpeed < RailGeometryEpsilon || XMVectorGetX(XMVector3LengthSq(cameraForward)) < RailGeometryEpsilon) return;
		XMVECTOR direction = XMVector3Normalize(departureVelocity);
		XMVECTOR target = XMVector3Normalize(cameraForward);
		float angle = acosf(clamp(XMVectorGetX(XMVector3Dot(direction, target)), -1.0f, 1.0f));
		float turn = min(angle, DegreesToRadians(RailEndTurnDegreesPerSecond) * deltaTime);
		if (turn <= 0.0f) return;
		XMVECTOR axis = XMVector3Cross(direction, target);
		if (XMVectorGetX(XMVector3LengthSq(axis)) < RailGeometryEpsilonSq)
		{
			axis = upVector - direction * XMVectorGetX(XMVector3Dot(upVector, direction));
			if (XMVectorGetX(XMVector3LengthSq(axis)) < RailGeometryEpsilonSq)
			{
				XMVECTOR fallback = fabsf(XMVectorGetY(direction)) < 0.9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0);
				axis = fallback - direction * XMVectorGetX(XMVector3Dot(fallback, direction));
			}
		}
		XMVECTOR rotation = XMQuaternionRotationAxis(XMVector3Normalize(axis), turn);
		departureVelocity = XMVector3Normalize(XMVector3Rotate(direction, rotation)) * flightSpeed;
	}

	float GetRailEndCaptureRadius() const
	{
		float jumpDistance = max(jumpStartImpulse, 0.0f) / (60.0f * max(1.0f - jumpDeAccel, 0.0001f));
		return railCaptureRadiusScale * max(RailCaptureMinRadius, 2.0f * jumpDistance);
	}

	int FindRailEndTargetLine(int& targetSegment) const
	{
		targetSegment = -1;
		float flightSpeed = XMVectorGetX(XMVector3Length(departureVelocity));
		if (flightSpeed < RailGeometryEpsilon) return -1;
		XMVECTOR direction = departureVelocity / flightSpeed;
		float radius = GetRailEndCaptureRadius();
		float lookAhead = max(RailEndFlightDuration - railEndFlightTime, 0.0f) * flightSpeed;
		if (lookAhead < RailGeometryEpsilon) return -1;
		XMVECTOR travel = direction * lookAhead;
		float travelLengthSq = lookAhead * lookAhead;
		RailTargetScore bestScore = { radius * radius, -1.0f, 1e30f };
		int bestLine = -1;
		float endMargin = GetRailContactRadius();

		for (int i = 0; i < Object::starLineList.lineCount; ++i)
		{
			const auto& line = Object::starLineList.line[i];
			float lineLength = 0.0f;
			for (int j = 0; j + 1 < line.pointCount; ++j)
				lineLength += XMVectorGetX(XMVector3Length(F2V(line.point[j + 1]) - F2V(line.point[j])));
			float segmentStart = 0.0f;
			for (int j = 0; j + 1 < line.pointCount; ++j)
			{
				XMVECTOR start = F2V(line.point[j]);
				XMVECTOR segment = F2V(line.point[j + 1]) - start;
				float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
				if (lengthSq < RailGeometryEpsilonSq) continue;
				float length = sqrtf(lengthSq);
				float alongStart = segmentStart;
				segmentStart += length;
				XMVECTOR tangent = segment / length;
				float alignment = XMVectorGetX(XMVector3Dot(direction, tangent));
				float startFraction = alignment < 0.0f ? clamp((endMargin - alongStart) / length, 0.0f, 1.0f) : 0.0f;
				float endFraction = alignment > 0.0f ? clamp((lineLength - endMargin - alongStart) / length, 0.0f, 1.0f) : 1.0f;
				if (endFraction <= startFraction) continue;
				start += segment * startFraction;
				segment *= endFraction - startFraction;
				lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
				XMVECTOR offset = pos - start;
				float time = FindClosestRailApproachTime(travel, travelLengthSq, segment, lengthSq, offset);
				float travelAlongSegment = XMVectorGetX(XMVector3Dot(travel, segment));
				float offsetAlongSegment = XMVectorGetX(XMVector3Dot(segment, offset));
				float segmentFraction = clamp((travelAlongSegment * time + offsetAlongSegment) / lengthSq, 0.0f, 1.0f);
				XMVECTOR projected = start + segment * segmentFraction;
				float missSq = XMVectorGetX(XMVector3LengthSq(projected - pos - travel * time));
				float aheadFraction = clamp(XMVectorGetX(XMVector3Dot(pos + travel - start, segment)) / lengthSq, 0.0f, 1.0f);
				XMVECTOR aheadPoint = start + segment * aheadFraction;
				float aheadTime = clamp(XMVectorGetX(XMVector3Dot(aheadPoint - pos, direction)) / lookAhead, 0.0f, 1.0f);
				float aheadMissSq = XMVectorGetX(XMVector3LengthSq(aheadPoint - pos - travel * aheadTime));
				if (aheadMissSq <= missSq + RailGeometryEpsilon)
				{
					projected = aheadPoint;
					missSq = aheadMissSq;
				}
				float forward = XMVectorGetX(XMVector3Dot(projected - pos, direction));
				bool behindFlight = forward <= RailForwardTolerance;
				bool outsideCaptureRadius = missSq > radius * radius;
				bool outsideForwardCone = missSq * RailCaptureConeCotangentSq > forward * forward;
				if (behindFlight || outsideCaptureRadius || outsideForwardCone) continue;
				float alignmentAbs = fabsf(alignment);
				bool crossesFlight = alignmentAbs < RailCaptureMinAlignment;
				bool missesContact = missSq > endMargin * endMargin;
				if (crossesFlight && missesContact) continue;
				RailTargetScore score = { missSq, alignmentAbs, forward };
				if (bestLine < 0 || score.IsBetterThan(bestScore))
				{
					bestLine = i;
					targetSegment = j;
					bestScore = score;
				}
			}
		}
		return bestLine;
	}

	RailLandingPoint FindRailEndLandingPoint(float deltaTime, float& lineLength) const
	{
		XMVECTOR flightDirection = XMVector3Normalize(departureVelocity);
		float contactRadius = GetRailContactRadius();
		const auto& line = Object::starLineList.line[railEndTargetLine];
		float previousAlongPosition = 0.0f;
		for (int j = 0; j + 1 < line.pointCount && (float)j < pointIndex; ++j)
			previousAlongPosition += XMVectorGetX(XMVector3Length(F2V(line.point[j + 1]) - F2V(line.point[j]))) * min(pointIndex - (float)j, 1.0f);
		float maxAlongStep = 2.0f * GetRailEndCaptureRadius() + XMVectorGetX(XMVector3Length(departureVelocity)) * deltaTime;
		RailLandingPoint best;
		lineLength = 0.0f;
		for (int j = 0; j + 1 < line.pointCount; ++j)
		{
			XMVECTOR start = F2V(line.point[j]);
			XMVECTOR segment = F2V(line.point[j + 1]) - start;
			float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
			if (lengthSq < RailGeometryEpsilonSq) continue;
			float length = sqrtf(lengthSq);
			float segmentFraction = clamp(XMVectorGetX(XMVector3Dot(pos - start, segment)) / lengthSq, 0.0f, 1.0f);
			XMVECTOR projected = start + segment * segmentFraction;
			float distanceSq = XMVectorGetX(XMVector3LengthSq(pos - projected));
			bool contact = distanceSq <= contactRadius * contactRadius;
			bool inFlightPlane = false;
			float forwardLength = XMVectorGetX(XMVector3Dot(segment, flightDirection));
			if (!contact && fabsf(forwardLength) > RailGeometryEpsilon)
			{
				float planeFraction = XMVectorGetX(XMVector3Dot(pos - start, flightDirection)) / forwardLength;
				if (planeFraction >= 0.0f && planeFraction <= 1.0f)
				{
					segmentFraction = planeFraction;
					projected = start + segment * segmentFraction;
					distanceSq = XMVectorGetX(XMVector3LengthSq(pos - projected));
					inFlightPlane = true;
				}
			}
			RailLandingPoint candidate;
			candidate.pointIndex = (float)j + segmentFraction;
			candidate.distanceSq = distanceSq;
			candidate.alongPosition = lineLength + segmentFraction * length;
			candidate.position = projected;
			candidate.tangent = segment / length;
			candidate.touching = contact;
			candidate.inFlightPlane = inFlightPlane;
			bool staysNearPreviousPoint = fabsf(candidate.alongPosition - previousAlongPosition) <= maxAlongStep;
			if (staysNearPreviousPoint && candidate.IsBetterThan(best)) best = candidate;
			lineLength += length;
		}
		return best;
	}

	float GetRailLandingSpeed(XMVECTOR approachVelocity, XMVECTOR tangent) const
	{
		return clamp(XMVectorGetX(XMVector3Dot(approachVelocity, tangent)), -maxSpeed, maxSpeed);
	}

	void CompleteRailEndLanding(XMVECTOR position, float alongSpeed)
	{
		pos = position;
		speed = alongSpeed;
		gravity.mode = false;
		gravity.progress = 0.0f;
		gravity.acceleratedT = 1.0f;
		railEndFlight = false;
		railEndTargetLine = -1;
		departureVelocity = XMVectorZero();
		railEndFlightTime = 0.0f;
		jumpSourceLine = -1;
		respawnInProgress = false;
		axisAngle = 0.0f;
		axisAngleSpeed = 0.0f;
	}

	void ProcessRailEndLanding(float deltaTime)
	{
		if (railEndTargetLine < 0 || railEndTargetLine >= Object::starLineList.lineCount ||
			Object::starLineList.line[railEndTargetLine].pointCount < 2)
		{
			ReleaseRailEndTarget();
			return;
		}

		pos += departureVelocity * deltaTime;
		float lineLength = 0.0f;
		RailLandingPoint landing = FindRailEndLandingPoint(deltaTime, lineLength);
		XMVECTOR flightDirection = XMVector3Normalize(departureVelocity);

		float forwardOffset = XMVectorGetX(XMVector3Dot(landing.position - pos, flightDirection));
		float alongSpeed = GetRailLandingSpeed(departureVelocity, landing.tangent);
		bool targetBehindFlight = forwardOffset < -RailForwardTolerance && !landing.touching && !landing.inFlightPlane;
		float offsetAlongRail = XMVectorGetX(XMVector3Dot(pos - landing.position, landing.tangent));
		bool passedForwardEnd = alongSpeed > 0.0f && lineLength - landing.alongPosition < RailGeometryEpsilon && offsetAlongRail > 0.0f;
		bool passedBackwardEnd = alongSpeed < 0.0f && landing.alongPosition < RailGeometryEpsilon && offsetAlongRail < 0.0f;
		if (landing.pointIndex < 0.0f || targetBehindFlight || passedForwardEnd || passedBackwardEnd)
		{
			ReleaseRailEndTarget();
			railEndFlightTime += deltaTime;
			return;
		}

		lineIndex = railEndTargetLine;
		pointIndex = landing.pointIndex;
		posOnLine = landing.position;
		landingUp = CalculateAndSpreadLandingUp(pos, landing.position, lineIndex, pointIndex);
		float distance = sqrtf(landing.distanceSq);
		startAirDistance = max(startAirDistance, max(distance, 0.001f));
		gravity.progress += railAttractionSpeed * deltaTime / max(distance, RailGeometryEpsilon);
		if (landing.touching) gravity.progress = 1.0f;
		float progress = clamp(gravity.progress, 0.0f, 1.0f);
		gravity.acceleratedT = progress * progress;
		pos = XMVectorLerp(pos, landing.position, gravity.acceleratedT);
		if (gravity.acceleratedT <= 0.99f) return;

		CompleteRailEndLanding(landing.position, alongSpeed);
	}

	RailCaptureHit FindRailEndCapture(float deltaTime) const
	{
		int preferredSegment = -1;
		int preferredLine = FindRailEndTargetLine(preferredSegment);
		const float captureRadius = GetRailEndCaptureRadius();
		const float radiusSq = captureRadius * captureRadius;
		const float endMargin = GetRailContactRadius();
		XMVECTOR flightStart = pos;
		XMVECTOR travel = departureVelocity * deltaTime;
		float travelLengthSq = XMVectorGetX(XMVector3LengthSq(travel));
		RailCaptureHit best;
		best.distanceSq = radiusSq;

		if (preferredLine < 0) return best;
		const auto& line = Object::starLineList.line[preferredLine];
		float lineLength = 0.0f;
		float preferredStart = 0.0f;
		float preferredEnd = 0.0f;
		for (int j = 0; j + 1 < line.pointCount; ++j)
		{
			if (j == preferredSegment) preferredStart = lineLength;
			lineLength += XMVectorGetX(XMVector3Length(F2V(line.point[j + 1]) - F2V(line.point[j])));
			if (j == preferredSegment) preferredEnd = lineLength;
		}

		float distanceAlongLine = 0.0f;
		for (int j = 0; j + 1 < line.pointCount; ++j)
		{
			XMVECTOR start = F2V(line.point[j]);
			XMVECTOR segment = F2V(line.point[j + 1]) - start;
			float segmentLength = XMVectorGetX(XMVector3Length(segment));
			float segmentStart = distanceAlongLine;
			distanceAlongLine += segmentLength;
			if (distanceAlongLine < preferredStart - 2.0f * captureRadius || segmentStart > preferredEnd + 2.0f * captureRadius) continue;
			if (segmentLength < RailGeometryEpsilon) continue;

			float segmentLengthSq = segmentLength * segmentLength;
			XMVECTOR offset = flightStart - start;
			float hitTime;
			if (!TryFindRailCaptureTime(travel, travelLengthSq, segment, segmentLengthSq, offset, radiusSq, hitTime)) continue;

			XMVECTOR tangent = segment / segmentLength;
			XMVECTOR hitPosition = flightStart + travel * hitTime;
			float projection = XMVectorGetX(XMVector3Dot(hitPosition - start, tangent)) / segmentLength;
			float alongSpeed = XMVectorGetX(XMVector3Dot(departureVelocity, tangent));
			float segmentFraction = clamp(projection, 0.0f, 1.0f);
			float alongPosition = segmentStart + segmentFraction * segmentLength;
			if (alongPosition < preferredStart - 2.0f * captureRadius || alongPosition > preferredEnd + 2.0f * captureRadius) continue;
			if ((alongSpeed > 0.0f && lineLength - alongPosition < endMargin) ||
				(alongSpeed < 0.0f && alongPosition < endMargin)) continue;

			XMVECTOR projected = start + segment * segmentFraction;
			float distanceSq = XMVectorGetX(XMVector3LengthSq(projected - hitPosition));
			bool leavingSegment = (projection < 0.0f && alongSpeed < 0.0f) || (projection > 1.0f && alongSpeed > 0.0f);
			if (leavingSegment && HasCloserRailProjection(preferredLine, hitPosition, distanceSq, RailGeometryEpsilon)) continue;
			if (best.lineIndex < 0 || hitTime < best.time || (hitTime == best.time && distanceSq < best.distanceSq))
			{
				best.time = hitTime;
				best.distanceSq = distanceSq;
				best.lineIndex = preferredLine;
				best.pointIndex = (float)j + segmentFraction;
				best.position = projected;
			}
		}
		return best;
	}

	void ProcessRailEndGravity(float deltaTime)
	{
		if (railEndTargetLine >= 0)
		{
			ProcessRailEndLanding(deltaTime);
			return;
		}

		RailCaptureHit hit = FindRailEndCapture(deltaTime);
		pos += departureVelocity * deltaTime * hit.time;
		railEndFlightTime += deltaTime * hit.time;
		if (hit.lineIndex < 0) return;

		railEndTargetLine = hit.lineIndex;
		lineIndex = hit.lineIndex;
		pointIndex = hit.pointIndex;
		posOnLine = hit.position;
		landingUp = CalculateAndSpreadLandingUp(pos, hit.position, lineIndex, pointIndex);
		startAirDistance = max(sqrtf(hit.distanceSq), 0.001f);
		ProcessRailEndLanding(deltaTime * (1.0f - hit.time));
	}

	void ProcessRailEndFlight(float deltaTime, XMVECTOR cameraForward)
	{
		float remainingStep = max(deltaTime - railEndStepConsumed, 0.0f);
		railEndStepConsumed = 0.0f;
		if (railEndTargetLine >= 0)
		{
			ProcessRailEndLanding(remainingStep);
			return;
		}
		float flightStep = min(remainingStep, max(RailEndFlightDuration - railEndFlightTime, 0.0f));
		SteerRailEndFlight(flightStep, cameraForward);
		ProcessRailEndGravity(flightStep);
		if (railEndFlight && railEndTargetLine >= 0 && remainingStep > flightStep)
			ProcessRailEndLanding(remainingStep - flightStep);
		bool flightExpired = railEndFlightTime >= RailEndFlightDuration - 0.00001f;
		if (railEndFlight && railEndTargetLine < 0 && flightExpired)
		{
			dead = true;
			health = 0.0f;
			Log("Rail end flight expired\n");
			Respawn(true);
		}
	}

	void ProcessGravity(float deltaTime, XMVECTOR cameraForward = XMVectorZero())
	{
		if (railEndFlight)
		{
			ProcessRailEndFlight(deltaTime, cameraForward);
			return;
		}

		float minDistance = 1e9f;
		float4 bestProjPoint = { 0,0,0,0 };
		int bestLineIndex = -1;
		float bestPointIndex = 0.0f;
		bool found = false;

		// Ищем ближайший отрезок
		for (int i = 0; i < Object::starLineList.lineCount; i++)
		{
			// Проходим по отрезкам: от j до j+1
			for (int j = 0; j + 1 < Object::starLineList.line[i].pointCount; j++)
			{
				float4 p1 = Object::starLineList.line[i].point[j];
				float4 p2 = Object::starLineList.line[i].point[j + 1];

				// Проецируем текущую позицию на отрезок
				float4 proj = projectPointToLine(V2F(pos), p1, p2);

				// Считаем расстояние от игрока до его проекции на этот отрезок
				float dst = distance(V2F(pos), proj);

				if (dst < minDistance)
				{
					minDistance = dst;
					bestProjPoint = proj;
					bestLineIndex = i;
					// Точный дробный индекс на линии
					bestPointIndex = (float)j + fracPointIndex;
					found = true;
				}
			}
		}

		if (found)
		{
			lineIndex = bestLineIndex;
			pointIndex = bestPointIndex;

			// Загружаем векторы
			XMVECTOR startPos = pos;

			XMVECTOR endPos = F2V(bestProjPoint);

			landingUp = CalculateAndSpreadLandingUp(startPos, endPos, lineIndex, pointIndex);

			// Рассчитываем текущее расстояние
			XMVECTOR distVector = DirectX::XMVector3Length(DirectX::XMVectorSubtract(endPos, startPos));
			float distance;
			XMStoreFloat(&distance, distVector);
			float step = (gravity.speed * deltaTime) / max(distance, 0.000001f);

			// Прибавляем шаг к общему прогрессу
			gravity.progress += step;

			// Ограничиваем прогресс единицей
			float t = clamp(gravity.progress, 0. ,1.);

			// для эффекта разгона
			gravity.acceleratedT = t * t;

			pos = DirectX::XMVectorLerp(startPos, endPos, gravity.acceleratedT);

			if (gravity.acceleratedT > 0.99f)
			{
				gravity.acceleratedT = 1.;
				gravity.mode = false;
				gravity.progress = 0.0f;
				pos = endPos;
				if (jumpSourceLine >= 0)
					speed = GetRailLandingSpeed(jumpForwardVelocity, getSmoothTangent());
				jumpSourceLine = -1;
				jumpForwardVelocity = XMVectorZero();
				jump = false;
				jumpHeight = 0.0f;
				respawnInProgress = false;
				axisAngle = 0;
				axisAngleSpeed = 0;

			}

		}
	}

	void processLanding(float deltaTime)
	{
		landingTimer += deltaTime;

		if (gravity.mode)
		{
			mesh.StopAnimation(1);
			mesh.StopAnimation(3);
			mesh.StopAnimation(13);
			mesh.StopAnimation(6);
			mesh.StopAnimation(7, 0);
			mesh.StopAnimation(8);
			mesh.PlayAnimation(5);
			landingTimer = 0;
		}
		else {
			if (mesh.playStates[5].isPlaying) {
				dx11::Audio::Play("Landing");
			}

			mesh.StopAnimation(5);
			if (railEndBraking && railEndBrakeTime < RailEndBrakeDuration)
			{
				mesh.StopAnimation(1);
				mesh.StopAnimation(3);
				mesh.StopAnimation(13);
				mesh.StopAnimation(7, 0);
				mesh.StopAnimation(8);
				mesh.PlayAnimation(6);
			}

			airDashCharge = true;
		}

		float landindDur = .5;

		landingTimer = clamp(landingTimer, 0., landindDur);
		landingCoef = landingTimer / landindDur;
		float smoothLT = pow(smoothstep(0, 1, landingTimer / landindDur), .5);

		//присед при приземлении
		if (!gravity.mode && !isCharging)
		{
			jumpChargeProgress = 1. - .5 * sin(PI * smoothLT) * lastJumpAmpPercent;
		}

		//if (!gravity.mode && jumpChargeProgress != 1.0f) {
			Object::MeshInstance::ClipPlayState& clip = mesh.playStates[2];

			clip.currentTime = (1 - jumpChargeProgress) * clip.duration;

			if (jumpChargeProgress != 1.0f) {
				mesh.PlayAnimation(2);
			}
			else {
				mesh.StopAnimation(2);
			}
		//}
	}

	void Respawn(bool force = false)
	{
		const bool wasDead = dead;
		const bool wasFalling = fellOffLine;
		const bool wasFirstRun = firstRun;

		if (firstRun || force || (!victory && GetAsyncKeyState('R')))

		{
			if (dead)
			{
				dead = false;

				invulnerabilityTimer = 0.0f;

				if (collider)
				{
					collider->isTouchable = true;
				}
			}
			health = maxHealth;

			if (!firstRun && !force)
			{
				while (GetAsyncKeyState('R')) { Sleep(16); };
			}

			dx11::Audio::Play("Player_Spawn");

			respawnInProgress = true;
			landingUpLine = -1;
			railEndFlight = false;
			railEndTargetLine = -1;
			departureVelocity = XMVectorZero();
			railEndFlightTime = 0.0f;
			railEndStepConsumed = 0.0f;
			railEndBraking = false;
			railEndBrakeTime = 0.0f;
			railEndBrakeSpeed = 0.0f;
			jumpSourceLine = -1;
			jumpForwardVelocity = XMVectorZero();
			speed = 0.0f;
			jump = false;
			jumpHeight = 0.0f;
			isCharging = false;
			chargeTimer = 0.0f;
			jumpChargeProgress = 1.0f;
			axisAngleSpeed = 0.0f;
			gravity.acceleratedT = 0.0f;

			previousCrossingLine = -1;
			railStepTimeLeft = 0.0f;
			cameraFirstFrame = true;
			srand(timer::frameBeginTime);
			firstRun = false;
			int range = 2;

			//float4 sp = Object::GetStarPos(Object::START_STAR);
			//pos = getRandVector4() * 5 + F2V(sp);   // небольшой разброс вокруг звезды
			//startAirDistance = length3(V2F(pos - F2V(sp))) + 1.0f;

			pos = getRandVector4() * range;
			startAirDistance = length3(V2F(pos));
			
			//int startLine = rand()% Object::starLineList.lineCount;
			//int startPoint = rand() % (Object::starLineList.line[startLine].pointCount-2)+1;

			/*
			int startLine = 0;
			int startPoint = 0;

			if (!wasFirstRun && (wasDead || wasFalling))
			{
				startLine = lastLineIndex;
			}

			const int lineCount = Object::starLineList.lineCount;

			if (lineCount <= 0)
				return;

			startLine = clamp(startLine, 0, lineCount - 1);

			const int pointCount = Object::starLineList.line[startLine].pointCount;

			if (pointCount <= 0)
				return;

			startPoint = 0;

			lineIndex = startLine;
			pointIndex = (float)startPoint;
			lastLineIndex = startLine;

			float4 destPoint = Object::starLineList.line[startLine].point[startPoint];

			// Сброс причины предыдущего схода.
			fellOffLine = false;

			//destPoint = { 25455 /100., 15806 / 100., 25800 / 100. };

			pos += F2V(destPoint);

			*/

			int startLine = 0;
			int startPoint = 0;

			const bool returnToLastLine = !wasFirstRun && (wasDead || wasFalling);

			if (returnToLastLine)
			{
				startLine = lastLineIndex;
			}

			const int lineCount = Object::starLineList.lineCount;

			if (lineCount <= 0)
				return;

			startLine = clamp(startLine, 0, lineCount - 1);

			const int pointCount = Object::starLineList.line[startLine].pointCount;

			if (pointCount <= 0)
				return;

			startPoint = 0;

			lineIndex = startLine;
			pointIndex = (float)startPoint;
			lastLineIndex = startLine;

			float4 destPoint = Object::starLineList.line[startLine].point[startPoint];

			// Начальный спавн (и ручной респавн по R) идёт на стартовой звезде №3.
			// После смерти или падения возвращаемся к последней линии, как раньше.
			if (!returnToLastLine)
			{
				destPoint = Object::GetStarPos(Object::START_STAR);
			}

			// Сброс причины предыдущего схода.
			fellOffLine = false;

			pos += F2V(destPoint);
			posOnLine = F2V(destPoint);

			posOnLine = F2V(destPoint);
			gravity.mode = true;
			gravity.progress = 0.0f;

			forwardVector = XMVECTOR{ 0,0,1 };
			upVector = XMVECTOR{ 0,1,0 };
			rightVector = XMVECTOR{ 1,0,0 };

			lastJumpAmpPercent = 1;
		}

	}
	
	//
	void UpdateCollider()
	{
		if (!collider)
			return;

		collider->position.x = XMVectorGetX(pos);
		collider->position.y = XMVectorGetY(pos);
		collider->position.z = XMVectorGetZ(pos);
		collider->position.w = 1.0f;
	}

	void Death()
	{
		dead = true;

		dx11::Audio::Play("Player_Death");
		if (collider)
			collider->isTouchable = false;

		Log("PLAYER DEAD\n");
	}

	void TakeDamage(float damage) override
	{
		if (dead)
			return;

		if (blocking) {
			Log("Damage blocked\n");
			if (invulnerabilityTimer <= 0.0f) {
				invulnerabilityTimer = 1.0f;
				dx11::Audio::Play("Shield_hit", false, 1.0f);
			}
			return;
		}

		if (invulnerabilityTimer > 0.0f)
			return;

		dx11::Audio::Play("Player_hit", false, 1.0f);
		health -= damage;

		if (health < 0.0f)
			health = 0.0f;

		invulnerabilityTimer = 1.0f;

		Log("PLAYER DAMAGE. NEW HEALTH: " + std::to_string(health) + " \n");

		if (health <= 0.0f)
		{
			Death();
		}
	}

	void UpdateDamageState(float deltaTime)
	{
		if (invulnerabilityTimer > 0.0f)
		{
			invulnerabilityTimer -= deltaTime;

			if (invulnerabilityTimer < 0.0f)
				invulnerabilityTimer = 0.0f;
		}
	}
	//

	void ProcessJump(float deltaTime)
	{
		//if (railEndFlight) return;

		// Настройки баланса зарядки (ПЕРЕВЕДЕНЫ В МИЛЛИСЕКУНДЫ)
		const float MIN_JUMP_IMPULSE = jumpStartImpulse / 20.0f;
		const float MAX_JUMP_IMPULSE = jumpStartImpulse;

		const float MAX_CHARGE_TIME = 600.0f; // 3000 мс = 3 секунды честной зарядки
		const float SLOWDOWN_DURATION = 200.0f;  // 800 мс = 0.8 секунды на торможение
		const float SHORT_CLICK_THRESHOLD = 40.0f; // 80 мс = анатомический порог быстрого клика

		const float UNROLL_SPEED = 0.05f;
		float chargeSpeedFactor = 1.0f;

		// 1. ЛОГИКА НАКОПЛЕНИЯ ЗАРЯДА И ВЫЧИСЛЕНИЯ ЗАМЕДЛЕНИЯ
		if (!gravity.mode)
		{
			// ЕСЛИ КНОПКА ЗАЖАТА
			if (inputController.jumpKeyIsDown)
			{
				// Первый кадр нажатия кнопки
				if (!isCharging)
				{
					isCharging = true;
					chargeTimer = 0.0f;
					// Жестко синхронизируем старт с вашим миллисекундным таймером
					inputController.jumpKeyDownTime = timer::GetCounter();
				}

				// Вычисляем точное физическое время удержания в миллисекундах
				double now = timer::GetCounter();
				chargeTimer = (float)(now - inputController.jumpKeyDownTime);

				// Вычисляем чистый прогресс зарядки (от 0.0 до 1.0)
				float currentProgress = chargeTimer / MAX_CHARGE_TIME;
				if (currentProgress > 1.0f) currentProgress = 1.0f;
				lastJumpAmpPercent = currentProgress;
				currentProgress = pow(currentProgress, .5);

				// Бленд плавно опускается сообразно проценту зарядки
				jumpChargeProgress = 1.0f - currentProgress;

				// Если передержали заряд дольше максимума — плавно тормозим
				if (chargeTimer > MAX_CHARGE_TIME)
				{
					float overchargeTime = chargeTimer - MAX_CHARGE_TIME;
					float slowdownProgress = overchargeTime / SLOWDOWN_DURATION;
					if (slowdownProgress > 1.0f) slowdownProgress = 1.0f;

					chargeSpeedFactor = 1.0f - slowdownProgress * 0.9f;
				}
			}
			// ЕСЛИ КНОПКА НЕ ЗАЖАТА, НО МЫ НАХОДИЛИСЬ В ПРОЦЕССЕ ЗАРЯДКИ — ПРЫГАЕМ!
			else if (!inputController.jumpKeyIsDown && isCharging)
			{
				isCharging = false;

				// Вычисляем чистую разницу времени между кликами в миллисекундах
				float exactHoldDuration = (float)(inputController.jumpKeyUpTime - inputController.jumpKeyDownTime);

				float progress = exactHoldDuration / MAX_CHARGE_TIME;
				if (progress > 1.0f) progress = 1.0f;

				// Ваша оригинальная S-образная кривая
				float smoothProgress = progress * progress * (3.0f - 2.0f * progress);
				jumpProgress = smoothProgress;
				//float smoothProgress = progress * progress * progress;

				jumpHeight = MIN_JUMP_IMPULSE + (MAX_JUMP_IMPULSE - MIN_JUMP_IMPULSE) * smoothProgress;

				railStepTimeLeft = 0.0f;
				jump = true;
				jumpSourceLine = lineIndex;
				landingUpLine = -1;
				railEndBraking = false;
				gravity.mode = true;
				gravity.progress = 0.0f;

				speed *= airSpeedAmp;
				// The airborne model can turn toward a rail without redirecting flight momentum.
				jumpForwardVelocity = forwardVector * speed;

				dx11::Audio::Play("Jump");
			}
			else
			{
				// Обычная стойка на нити без нажатий
				jumpChargeProgress = 1.0f;
			}
		}
		else
		{
			// === В ПОЛЕТЕ: БЫСТРО РАСПРЯМЛЯЕМ ДО 1 ===
			if (jumpChargeProgress < 1.0f)
			{
				float dt = deltaTime / (1. / 60.);
				jumpChargeProgress += (1.0f - jumpChargeProgress) * (1.0f - powf(UNROLL_SPEED, dt));
				if (jumpChargeProgress > 1.0f) jumpChargeProgress = 1.0f;
			}
		}

		// 2. ВАША ОРИГИНАЛЬНАЯ ЛОГИКА ПРИЗЕМЛЕНИЯ
		//if (jumpHeight < 1.01- pow(lastJumpAmpPercent,.25)) {
		if (jumpHeight < 1) {
			jumpHeight = 0;
			jump = false;
		}

		// 3. АДАПТИРОВАННАЯ ЛОГИКА ПЕРЕМЕЩЕНИЯ
		if (jump || gravity.mode)
		{
			XMVECTOR velocity = jumpHeight * upVector + jumpForwardVelocity + rightVector * axisAngleSpeed;
			if (!TryStartRailEndFlightFromJump(velocity, deltaTime))
				pos += velocity * deltaTime;
		}

		// 4. ВАША ОРИГИНАЛЬНАЯ ЛОГИКА ЗАТУХАНИЯ СКОРОСТИ ПРЫЖКА
		float dt = deltaTime / (1. / 60.);
		jumpHeight *= pow(jumpDeAccel, dt);


	}

	bool brakingSound = true;
	float stepTime = 0.0f;
	IXAudio2SourceVoice* glideVoice;
	IXAudio2SourceVoice* idleVoice;
	IXAudio2SourceVoice* bowstringVoice;

	void UpdateForwardInput(XMVECTOR worldLook)
	{
		const float alongRail = XMVectorGetX(XMVector3Dot(worldLook, lineTangent));
		if (fabsf(alongRail) > 0.05f) speedFactor = alongRail;
	}

	void ProcessMove(float deltaTime)
	{
		if (jump || gravity.mode) {
			mesh.StopAnimation(3);
			mesh.StopAnimation(13);
			mesh.StopAnimation(1);

			return;
		}

		if (railEndBraking)
		{
			float input = ((inputController.isForwardPressed() ? 1.0f : 0.0f) -
				(inputController.isBackwardPressed() ? 1.0f : 0.0f)) * sign(speedFactor);
			if (input * railEndBrakeSpeed < 0.0f)
			{
				railEndBraking = false;
				speed = 0.0f;
				mesh.StopAnimation(6);
			}
			else
			{
				railEndBrakeTime = min(railEndBrakeTime + deltaTime, RailEndBrakeDuration);
				if (railEndBrakeTime >= RailEndBrakeDuration - 0.00001f) railEndBrakeTime = RailEndBrakeDuration;
				float progress = railEndBrakeTime / RailEndBrakeDuration;
				speed = railEndBrakeSpeed * (1.0f - progress);
				mesh.StopAnimation(3);
				mesh.StopAnimation(13);
				mesh.StopAnimation(8);

				Object::MeshInstance::ClipPlayState& clip = mesh.playStates[6];
				clip.currentTime = progress * clip.duration;

				if (progress < 1.0f)
				{
					mesh.StopAnimation(1);
					mesh.PlayAnimation(6);
				}
				else
				{
					mesh.StopAnimation(6);
					mesh.PlayAnimation(1);
				}
				dx11::Audio::SetVolume(glideVoice, 0.0f);
				stepTime = 0.0f;
				ProcessAxisRotation(deltaTime);
				return;
			}
		}

		bool pressingMove = false;
		
		if (!isDashing) {
			// TODO При нажатии кнопки вперед, а потом при развороте больше одного раза звук торможения больше не проигрывается
			if (inputController.isForwardPressed())
			{
				// Плавный разгон вперед с учетом знака камеры
				if (sign(speed) == -1.0f * sign(speedFactor) && fabsf(speed) > 0.2f)
				{
					float dt = deltaTime / (1. / 6.);
					speed *= pow(autoBrake, dt);

					if (!brakingSound) {
						brakingSound = true;
						dx11::Audio::Play("Braking", false, 0.5f);
					}
					mesh.PlayAnimation(6);
				}
				else {
					speed += accel * sign(speedFactor) * deltaTime;

					mesh.StopAnimation(6);
				}

				pressingMove = true;
			}
			if (inputController.isBackwardPressed())
			{
				// Плавный разгон назад с учетом знака камеры
				if (sign(speed) == sign(speedFactor) && fabsf(speed) > 0.2f)
				{
					float dt = deltaTime / (1. / 6.);
					speed *= pow(autoBrake, dt);

					if (!brakingSound) {
						brakingSound = true;
						dx11::Audio::Play("Braking", false, 0.5f);
					}
					mesh.PlayAnimation(6);
				}
				else {
					speed -= accel * sign(speedFactor) * deltaTime;

					mesh.StopAnimation(6);
				}

				pressingMove = true;
			}
		}

		// Если ни одна кнопка движения не нажата — плавно тормозим (автобрейк)
		if (!pressingMove && !gravity.mode)
		{
			brakingSound = false;
			mesh.StopAnimation(6);

			float newSpeed = speed - accel * sign(speed) * deltaTime;
			if (sign(speed) == sign(newSpeed)) {
				speed = newSpeed;
			}
			else {
				speed = 0.0f;
			}

			float absSpeed = fabsf(speed);
			// Мягкое зануление совсем маленькой скорости, чтобы персонаж не полз бесконечно
			if (absSpeed < 0.001f) speed = 0.0f;

			if (absSpeed > 0.1f) {

				Object::MeshInstance::ClipPlayState& clip = mesh.playStates[8];
				clip.currentTime = (1 - absSpeed / maxSpeed) * clip.duration;

				mesh.PlayAnimation(8);
			}
			else {
				mesh.StopAnimation(8);
			}
		}
		else {
			mesh.StopAnimation(8);

			Object::MeshInstance::ClipPlayState& clip = mesh.playStates[6];
			clip.currentTime = (1 - fabsf(speed) / maxSpeed) * clip.duration;
		}

		// Жесткий зажим скорости в максимальные рамки
		float absSpeed = fabsf(speed);
		if (absSpeed > maxSpeed) {
			speed = max(maxSpeed, absSpeed - dashSlowing * deltaTime) * sign(speed);
		}
		//speed = clamp(speed, -maxSpeed, maxSpeed);

		if (mesh.playStates[8].isPlaying || mesh.playStates[2].isPlaying) {
			dx11::Audio::SetVolume(glideVoice, absSpeed / maxSpeed);
		}
		else {
			dx11::Audio::SetVolume(glideVoice, 0.0f);
		}
		dx11::Audio::SetVolume(idleVoice, 1 - min(absSpeed / 4.0f, 1.0f));

		// Логика включения анимаций ходьбы и бега
		if (pressingMove && absSpeed > 0.1f) {
			float weight = min(max(absSpeed - 5.0f, 0.0f) / 12.0f, 1.0f);
			mesh.playStates[13].weight = weight;
			mesh.playStates[3].weight = 1 - weight;

			float animSpeed = pow(absSpeed / 12.0f, 0.25f);
			mesh.playStates[13].speed = animSpeed * 0.5f;
			mesh.playStates[3].speed = animSpeed;

			mesh.PlayAnimation(3);
			mesh.PlayAnimation(13);

			mesh.StopAnimation(1);

			stepTime += deltaTime;
			if (stepTime > 0.37f / animSpeed) {
				stepTime = 0.0f;
				if (!mesh.playStates[2].isPlaying) {
					dx11::Audio::Play("Step", false, 0.5f);
				}
			}
		}
		else {
			mesh.StopAnimation(3);
			mesh.StopAnimation(13);

			mesh.PlayAnimation(1);

			stepTime = 0.0f;
		}

		// --- Логика вращения вокруг нити (A / D) ---
		ProcessAxisRotation(deltaTime);
	}

	void ProcessAxisRotation(float deltaTime)
	{
		if (isDashing) return;

		bool pressingRotation = false;
		if (inputController.isLeftPressed())
		{
			axisAngleSpeed -= axisAngleAccel*sign(speedFactor) *deltaTime;
			pressingRotation = true;
		}
		if (inputController.isRightPressed())
		{
			axisAngleSpeed += axisAngleAccel * sign(speedFactor) * deltaTime;
			pressingRotation = true;
		}

		if (!pressingRotation)
		{
			float dt = deltaTime / (1. / 6.);
			axisAngleSpeed *= pow(autoBrakeAxis, dt);
			if (fabsf(axisAngleSpeed) < 0.001f) axisAngleSpeed = 0.0f;
		}

		axisAngleSpeed = clamp(axisAngleSpeed, -maxAxisAngleSpeed, maxAxisAngleSpeed);
		axisAngle += axisAngleSpeed *deltaTime;
	}

	XMVECTOR getSmoothTangent()
	{
		const auto& currentLine = Object::starLineList.line[lineIndex];
		int maxPointIdx = currentLine.pointCount - 1;
		// Вычисление индексов и непрерывной дробной части
		int currIdx = clamp((int)floorf(pointIndex), 0, maxPointIdx - 1);
		int nextIdx = currIdx + 1;

		float t = clamp(pointIndex - (float)currIdx, 0.0f, 1.0f);

		XMVECTOR pCurrent = F2V(currentLine.point[currIdx]);
		XMVECTOR pNext = F2V(currentLine.point[nextIdx]);

		// ====================================================================
		// НЕПРЕРЫВНЫЙ СГЛАЖЕННЫЙ ТАНГЕНС ПУТИ
		// ====================================================================
		XMVECTOR tangentCurr = XMVector3Normalize(XMVectorSubtract(pNext, pCurrent));
		if (XMVector3Equal(tangentCurr, XMVectorZero()))
		{
			tangentCurr = XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
		}

		int futureIdx = clamp(nextIdx + 1, 0, maxPointIdx);
		XMVECTOR tangentNext = tangentCurr;
		if (nextIdx != futureIdx) {
			XMVECTOR pFuture = F2V(currentLine.point[futureIdx]);
			tangentNext = XMVector3Normalize(XMVectorSubtract(pFuture, pNext));
			if (XMVector3Equal(tangentNext, XMVectorZero()))
			{
				tangentNext = tangentCurr;
			}
		}

		XMVECTOR tangentSmooth = XMVector3Normalize(XMVectorLerp(tangentCurr, tangentNext, t));
		lineTangent = tangentSmooth;
		return tangentSmooth;
	}

	XMMATRIX getHeroOnRailsMatrix(XMVECTOR forward, XMVECTOR up, XMVECTOR right)
	{
		XMMATRIX rowMajorRot = XMMatrixIdentity();
		rowMajorRot.r[0] = right;
		rowMajorRot.r[1] = up;
		rowMajorRot.r[2] = forward;
		rowMajorRot.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);

		return rowMajorRot;
	}

	void OrientHeroTowardsLineInAir(float deltaTime)
	{
		if (railEndFlight)
		{
			Object::heroOnRails.r[3] = XMVectorSetW(pos, 1.0f);
			return;
		}

		// Проверяем, что индекс линии валиден и она существует
		if (lineIndex < 0 || lineIndex >= Object::starLineList.lineCount) return;
		const auto& currentLine = Object::starLineList.line[lineIndex];
		if (currentLine.pointCount < 2) return;

		int maxPointIdx = currentLine.pointCount - 1;

		XMVECTOR airTangent = getSmoothTangent();
		// During approach the local forward axis follows the incoming frame, even
		// when the destination's points happen to run in the opposite order.
		if (!respawnInProgress && lineIndex != lastLineIndex &&
			XMVectorGetX(XMVector3Dot(airTangent, Object::heroOnRails.r[2])) < 0.0f)
			airTangent = -airTangent;

		// 3. Вычисляем ТЕКУЩУЮ физическую дистанцию до нити приземления
		float distanceToLine = XMVectorGetX(XMVector3Length(XMVectorSubtract(pos, posOnLine)));
		if (distanceToLine < 0.001f) distanceToLine = 0.001f;

		XMVECTOR airUp = landingUp;

		// 5. Строим честный правый вектор целевого базиса
		XMVECTOR airRight = XMVector3Normalize(XMVector3Cross(airUp, airTangent));

		// 6. Собираем ЦЕЛЕВУЮ Row-Major матрицу, к которой персонаж должен быть развернут
		XMMATRIX targetAirMatrix = XMMatrixIdentity();
		targetAirMatrix.r[0] = airRight;
		targetAirMatrix.r[1] = airUp;
		targetAirMatrix.r[2] = airTangent;

		XMVECTOR targetQuat = XMQuaternionRotationMatrix(targetAirMatrix);

		// 7. Извлекаем текущую ориентацию из hero.mesh.model (чистый Row-Major без Transpose!)
		XMMATRIX currentWorldRow = Object::heroOnRails;
		currentWorldRow.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f); // Зануляем позицию для честного Decompose

		XMVECTOR currentScale, currentQuat, currentTrans;
		XMMatrixDecompose(&currentScale, &currentQuat, &currentTrans, currentWorldRow);

		// ====================================================================
		// МАТЕМАТИЧЕСКАЯ ГАРАНТИЯ: ИНТЕРПОЛЯЦИЯ ПО ПРОГРЕССУ РАССТОЯНИЯ
		// ====================================================================
		// Вычисляем, какой процент пути от точки спауна до нити персонаж уже пролетел.
		// На старте (distanceToLine == startAirDistance) progress равен 0.0f (тело летит свободно).
		// В момент касания (distanceToLine == 0.0f) progress равен строго 1.0f.
		airProgress = 1.0f - (distanceToLine / startAirDistance);
		airProgress = pow(airProgress, 2.5);
		airProgress = clamp(airProgress, 0.0f, 1.0f);
		// Зажимаем коэффициент в рамки [0, 1]
		float blendStep = pow(gravity.acceleratedT, .85);

		// Сферическая плавная интерполяция идет строго по пройденному пути!
		XMVECTOR smoothQuat = XMQuaternionSlerp(currentQuat, targetQuat, blendStep);

		// Восстанавливаем финальную сглаженную матрицу вращения кадра полета
		XMMATRIX finalAirRot = XMMatrixRotationQuaternion(smoothQuat);

		// Синхронизируем системные векторы
		forwardVector = finalAirRot.r[2];
		upVector = finalAirRot.r[1];
		rightVector = XMVector3Normalize(XMVector3Cross(upVector, forwardVector));

		// Встраиваем текущую физическую позицию полета в 4-ю строку матрицы
		finalAirRot.r[3] = XMVectorSetW(pos, 1.0f);

		// Отдаем в шейдер в чистом Row-Major под твой макрос mul((float3x3)model, pos)
		Object::heroOnRails = finalAirRot;

		//----------------

		axisAngle = lerp(axisAngle, 0, blendStep);
		axisAngleSpeed = lerp(axisAngleSpeed, 0, blendStep);
		//hero.axisAngle = 0;
		//hero.axisAngleSpeed = 0;

	}

	// Choose the nearest foothold on each rail using the actual smoothed 3D geometry.
	bool FindStepToNearbyRail(XMVECTOR origin, XMVECTOR look, XMVECTOR sourceTangent, int current,
		int& targetLine, float& targetPoint, XMVECTOR& targetPosition, float& targetSign) const
	{
		const float aimThreshold = 0.8f;
		const auto& source = Object::starLineList.line[lineIndex];
		const float alongSource = XMVectorGetX(XMVector3Dot(look, sourceTangent));
		const bool forward = alongSource >= 0.0f;
		const int endIndex = forward ? source.pointCount - 1 : 0;
		const XMVECTOR sourceEnd = F2V(source.point[endIndex]);
		const float contact = GetRailContactRadius();
		const bool leavingEnd = fabsf(alongSource) >= aimThreshold &&
			current == (forward ? endIndex - 1 : 0) &&
			XMVectorGetX(XMVector3LengthSq(sourceEnd - origin)) <= contact * contact;
		if (!leavingEnd && fabsf(alongSource) >= 0.99f) return false;

		float bestAlignment = -1.0f;
		float bestDistanceSq = RailStepDistance * RailStepDistance;
		for (int i = 0; i < Object::starLineList.lineCount; ++i)
		{
			if (i == lineIndex || i == previousCrossingLine) continue;
			const auto& line = Object::starLineList.line[i];
			if (line.aabbValid &&
				(XMVectorGetX(origin) < line.aabbMin.x - RailStepDistance || XMVectorGetX(origin) > line.aabbMax.x + RailStepDistance ||
				 XMVectorGetY(origin) < line.aabbMin.y - RailStepDistance || XMVectorGetY(origin) > line.aabbMax.y + RailStepDistance ||
				 XMVectorGetZ(origin) < line.aabbMin.z - RailStepDistance || XMVectorGetZ(origin) > line.aabbMax.z + RailStepDistance))
				continue;

			float distanceSq = RailStepDistance * RailStepDistance;
			int nearest = -1;
			float fraction = 0.0f;
			XMVECTOR foothold = XMVectorZero();
			XMVECTOR tangent = XMVectorZero();
			for (int j = 0; j + 1 < line.pointCount; ++j)
			{
				const XMVECTOR start = F2V(line.point[j]);
				const XMVECTOR segment = F2V(line.point[j + 1]) - start;
				const float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
				if (lengthSq < RailGeometryEpsilonSq) continue;
				const float t = clamp(XMVectorGetX(XMVector3Dot(origin - start, segment)) / lengthSq, 0.0f, 1.0f);
				const XMVECTOR point = start + segment * t;
				const float d = XMVectorGetX(XMVector3LengthSq(point - origin));
				if (d > distanceSq) continue;
				distanceSq = d;
				nearest = j;
				fraction = t;
				foothold = point;
				tangent = segment / sqrtf(lengthSq);
			}
			if (nearest < 0) continue;

			const XMVECTOR gap = foothold - origin;
			const float ahead = XMVectorGetX(XMVector3Dot(look, gap));
			const float across = distanceSq > RailGeometryEpsilonSq ? ahead / sqrtf(distanceSq) : 0.0f;
			const float along = XMVectorGetX(XMVector3Dot(look, tangent));
			const bool aimingAcross = across >= aimThreshold && (leavingEnd || across > fabsf(alongSource) + 0.015f);
			const bool continuation = leavingEnd && fabsf(along) >= aimThreshold &&
				XMVectorGetX(XMVector3Dot(foothold - sourceEnd, look)) >= -contact;
			if (!aimingAcross && !continuation) continue;

			float direction = along;
			if (fabsf(direction) < 0.2f)
			{
				const float sourceSign = fabsf(speed) > 0.001f ? sign(speed) : sign(alongSource);
				direction = sourceSign * XMVectorGetX(XMVector3Dot(sourceTangent, tangent));
			}
			const bool atStart = nearest == 0 && fraction <= RailGeometryEpsilon;
			const bool atEnd = nearest + 2 == line.pointCount && fraction >= 1.0f - RailGeometryEpsilon;
			if ((atStart && direction < 0.0f) || (atEnd && direction >= 0.0f))
			{
				if (fabsf(along) >= 0.2f)
				{
					if (!aimingAcross) continue;
					direction = 0.0f;
				}
				else direction = atStart ? 1.0f : -1.0f;
			}
			const float alignment = aimingAcross ? across : fabsf(along);
			if (alignment < bestAlignment - RailTargetScoreTolerance ||
				(fabsf(alignment - bestAlignment) <= RailTargetScoreTolerance && distanceSq >= bestDistanceSq)) continue;
			bestAlignment = alignment;
			bestDistanceSq = distanceSq;
			targetLine = i;
			targetPoint = (float)nearest + fraction;
			targetPosition = foothold;
			targetSign = fabsf(direction) > 0.05f ? sign(direction) : 0.0f;
		}
		return targetLine >= 0;
	}

	bool TrySwitchAtCrossing(XMVECTOR travelLook, float deltaTime)
	{
		if (lineIndex < 0 || lineIndex >= Object::starLineList.lineCount) return false;
		const auto& source = Object::starLineList.line[lineIndex];
		if (source.pointCount < 2) return false;

		if (gravity.mode || jump || isCharging) return false;
		const float junctionRadius = 2.0f;
		const float contactRadius = GetRailContactRadius();
		const float reach = min(junctionRadius, contactRadius + fabsf(speed) * deltaTime);
		const float reachSq = reach * reach;
		const float maxAlignment = 0.98f;
		const float minLookAlignment = 0.8f;
		const float lookAdvantage = 0.015f;

		const int current = clamp((int)floorf(pointIndex), 0, source.pointCount - 2);
		const XMVECTOR origin = XMVectorLerp(F2V(source.point[current]), F2V(source.point[current + 1]),
			clamp(pointIndex - (float)current, 0.0f, 1.0f));
		if (previousCrossingLine >= 0 && XMVectorGetX(XMVector3LengthSq(origin - lastCrossingPosition)) > junctionRadius * junctionRadius)
			previousCrossingLine = -1;
		if (XMVectorGetX(XMVector3LengthSq(travelLook)) < RailGeometryEpsilonSq)
		{
			previousCrossingLine = -1;
			return false;
		}
		if (railStepTimeLeft > 0.0f) return false;
		const XMVECTOR lookDirection = XMVector3Normalize(travelLook);
		const XMVECTOR sourceTangent = getSmoothTangent();
		const float currentAlignment = fabsf(XMVectorGetX(XMVector3Dot(sourceTangent, lookDirection)));
		const int crossingLineCount = currentAlignment + lookAdvantage < 1.0f ? Object::starLineList.lineCount : 0;

		int first = current;
		int last = current;
		while (first > 0 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[first]) - origin)) < reachSq)
			--first;
		while (last < source.pointCount - 2 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[last + 1]) - origin)) < reachSq)
			++last;

		float bestAlignment = -1.0f;
		float bestDistanceSq = 0.0f;
		float targetSign = 1.0f;
		int targetLine = -1;
		float targetPoint = 0.0f;
		XMVECTOR targetPosition = XMVectorZero();

		for (int i = 0; i < crossingLineCount; ++i)
		{
			if (i == lineIndex || i == previousCrossingLine) continue;
			const auto& line = Object::starLineList.line[i];
			if (line.aabbValid &&
				(XMVectorGetX(origin) < line.aabbMin.x - reach || XMVectorGetX(origin) > line.aabbMax.x + reach ||
				 XMVectorGetY(origin) < line.aabbMin.y - reach || XMVectorGetY(origin) > line.aabbMax.y + reach ||
				 XMVectorGetZ(origin) < line.aabbMin.z - reach || XMVectorGetZ(origin) > line.aabbMax.z + reach))
				continue;

			for (int j = 0; j + 1 < line.pointCount; ++j)
			{
				const XMVECTOR start = F2V(line.point[j]);
				const XMVECTOR segment = F2V(line.point[j + 1]) - start;
				const float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
				if (lengthSq < RailGeometryEpsilonSq) continue;
				const float nearFraction = clamp(XMVectorGetX(XMVector3Dot(origin - start, segment)) / lengthSq, 0.0f, 1.0f);
				if (XMVectorGetX(XMVector3LengthSq(start + segment * nearFraction - origin)) > reachSq) continue;
				const XMVECTOR tangent = segment / sqrtf(lengthSq);
				const float lookAlong = XMVectorGetX(XMVector3Dot(lookDirection, tangent));
				const float alignment = fabsf(lookAlong);
				if (alignment < minLookAlignment || alignment <= currentAlignment + lookAdvantage) continue;

				for (int k = first; k <= last; ++k)
				{
					const XMVECTOR sourceStart = F2V(source.point[k]);
					const XMVECTOR sourceSpan = F2V(source.point[k + 1]) - sourceStart;
					const float sourceLengthSq = XMVectorGetX(XMVector3LengthSq(sourceSpan));
					if (sourceLengthSq < RailGeometryEpsilonSq) continue;
					const float sourceAlignment = fabsf(XMVectorGetX(XMVector3Dot(sourceSpan, tangent)));
					if (sourceAlignment > maxAlignment * sqrtf(sourceLengthSq)) continue;

					const float sourceTime = FindClosestRailApproachTime(
						sourceSpan, sourceLengthSq, segment, lengthSq, sourceStart - start);
					const XMVECTOR sourcePoint = sourceStart + sourceSpan * sourceTime;
					const float fraction = clamp(XMVectorGetX(XMVector3Dot(sourcePoint - start, segment)) / lengthSq, 0.0f, 1.0f);
					const XMVECTOR projected = start + segment * fraction;
					const float separationSq = XMVectorGetX(XMVector3LengthSq(projected - sourcePoint));
					const float distanceSq = XMVectorGetX(XMVector3LengthSq(projected - origin));
					const float sourceDistanceSq = XMVectorGetX(XMVector3LengthSq(sourcePoint - origin));
					if (separationSq > contactRadius * contactRadius || distanceSq > reachSq || sourceDistanceSq > reachSq) continue;

					if ((j == 0 && fraction <= RailGeometryEpsilon && lookAlong < 0.0f) ||
						(j + 2 == line.pointCount && fraction >= 1.0f - RailGeometryEpsilon && lookAlong > 0.0f)) continue;
					const float ahead = XMVectorGetX(XMVector3Dot(sourcePoint - origin, sourceTangent)) * sign(speed);
					if (ahead < -contactRadius) continue;

					const float scoreDistanceSq = distanceSq + separationSq;
					if (alignment < bestAlignment - RailTargetScoreTolerance ||
						(fabsf(alignment - bestAlignment) <= RailTargetScoreTolerance && scoreDistanceSq >= bestDistanceSq)) continue;
					bestAlignment = alignment;
					bestDistanceSq = scoreDistanceSq;
					targetSign = sign(lookAlong);
					targetLine = i;
					targetPoint = (float)j + fraction;
					targetPosition = projected;
				}
			}
		}

		if (targetLine < 0)
		{
			if (!FindStepToNearbyRail(origin, lookDirection, sourceTangent, current,
				targetLine, targetPoint, targetPosition, targetSign)) return false;
			railStepOffset = origin - targetPosition;
			if (XMVectorGetX(XMVector3LengthSq(railStepOffset)) > RailGeometryEpsilonSq)
				railStepTimeLeft = RailStepDuration;
		}
		previousCrossingLine = lineIndex;
		lastCrossingPosition = targetPosition;
		lineIndex = targetLine;
		pointIndex = targetPoint;
		posOnLine = targetPosition;
		pos = railStepTimeLeft > 0.0f ? origin : targetPosition;
		const XMVECTOR targetTangent = getSmoothTangent();
		speed = fabsf(speed) * targetSign;

		XMVECTOR retainedUp = upVector - targetTangent * XMVectorGetX(XMVector3Dot(upVector, targetTangent));
		if (XMVectorGetX(XMVector3LengthSq(retainedUp)) < RailGeometryEpsilonSq)
			retainedUp = sourceTangent - targetTangent * XMVectorGetX(XMVector3Dot(sourceTangent, targetTangent));
		if (XMVectorGetX(XMVector3LengthSq(retainedUp)) > RailGeometryEpsilonSq)
			SpreadLandingUpVector(lineIndex, (int)pointIndex, XMVector3Normalize(retainedUp));

		axisAngle = 0.0f;
		axisAngleSpeed = 0.0f;
		railEndBraking = false;
		return true;
	}

	void UpdateHeroOnLine(float deltaTime)
	{
		if (lineIndex < 0 || lineIndex >= Object::starLineList.lineCount) return;

		lastLineIndex = lineIndex; //take last line index

		const auto& currentLine = Object::starLineList.line[lineIndex];
		if (currentLine.pointCount < 2) return;

		int maxPointIdx = currentLine.pointCount - 1;
		pointIndex = clamp(pointIndex, 0.0f, (float)maxPointIdx);

		const bool movingForward = speed > 0.0f;
		float remainingDistance = fabsf(speed) * deltaTime;
		bool leavesRail = false;

		while (remainingDistance > 0.0f)
		{
			int segmentIdx = movingForward ? (int)floorf(pointIndex) : (int)ceilf(pointIndex) - 1;
			segmentIdx = clamp(segmentIdx, 0, maxPointIdx - 1);
			XMVECTOR segment = F2V(currentLine.point[segmentIdx + 1]) - F2V(currentLine.point[segmentIdx]);
			float segmentLength = XMVectorGetX(XMVector3Length(segment));
			float endIndex = (float)(movingForward ? segmentIdx + 1 : segmentIdx);
			float distanceToEnd = fabsf(endIndex - pointIndex) * segmentLength;

			if (remainingDistance < distanceToEnd)
			{
				pointIndex += (movingForward ? remainingDistance : -remainingDistance) / segmentLength;
				remainingDistance = 0.0f;
				break;
			}

			remainingDistance -= distanceToEnd;
			pointIndex = endIndex;
			if (pointIndex == (movingForward ? (float)maxPointIdx : 0.0f))
			{
				leavesRail = true;
				break;
			}
		}

		int currIdx = clamp((int)floorf(pointIndex), 0, maxPointIdx - 1);
		int nextIdx = currIdx + 1;

		XMVECTOR pCurrent = F2V(currentLine.point[currIdx]);
		XMVECTOR pNext = F2V(currentLine.point[nextIdx]);

		XMVECTOR tangentSmooth = getSmoothTangent();
		if (leavesRail)
		{
			XMVECTOR endpoint;
			GetRailEnd(lineIndex, movingForward, endpoint, tangentSmooth);
			lineTangent = tangentSmooth;
			if (fabsf(speed) <= maxSpeed * RailEndMinSpeedRatio)
			{
				if (!railEndBraking)
				{
					railEndBraking = true;
					railEndBrakeTime = 0.0f;
					railEndBrakeSpeed = speed;
					dx11::Audio::Play("Braking", false, 0.5f);
				}
				leavesRail = false;
			}
		}

		float t = clamp(pointIndex - (float)currIdx, 0.0f, 1.0f);
		posOnLine = XMVectorLerp(pCurrent, pNext, t);

		// ====================================================================
		// СВЯЗЫВАНИЕ ЧЕРЕЗ СКОМПОНОВАННЫЙ МАССИВ upVector (ПЛАВНЫЙ БАЗИС КВАТЕРНИОНОВ)
		// ====================================================================
		// Извлекаем волнообразно распределенные апвекторы для левой и правой вершин отрезка
		XMVECTOR upCurr = F2V(currentLine.upVector[currIdx]);
		XMVECTOR upNext = F2V(currentLine.upVector[nextIdx]);

		// Строим жестко ортогональные тройки векторов в вершинах, привязываясь к общему tangentSmooth
		XMVECTOR rightCurr = XMVector3Normalize(XMVector3Cross(upCurr, tangentSmooth));
		XMMATRIX matRotCurr = XMMatrixIdentity();
		matRotCurr.r[0] = rightCurr; matRotCurr.r[1] = upCurr; matRotCurr.r[2] = tangentSmooth;
		XMVECTOR qCurr = XMQuaternionRotationMatrix(matRotCurr);

		XMVECTOR rightNext = XMVector3Normalize(XMVector3Cross(upNext, tangentSmooth));
		XMMATRIX matRotNext = XMMatrixIdentity();
		matRotNext.r[0] = rightNext; matRotNext.r[1] = upNext; matRotNext.r[2] = tangentSmooth;
		XMVECTOR qNext = XMQuaternionRotationMatrix(matRotNext);

		// Сферическая интерполяция кватернионов рельса (идеальная непрерывность на стыках без микро-кивков)
		XMVECTOR qSmooth = XMQuaternionSlerp(qCurr, qNext, t);
		XMMATRIX matSmooth = XMMatrixRotationQuaternion(qSmooth);

		// Достаем идеально сглаженные опорные оси
		XMVECTOR HeroRightBase = matSmooth.r[0];
		XMVECTOR HeroUpBase = matSmooth.r[1];

		// ====================================================================
		// УПРАВЛЕНИЕ ТВИСТОМ ВОКРУГ СГЛАЖЕННОГО ТАНГЕНСА
		// ====================================================================
		XMMATRIX twistMatrix = XMMatrixRotationAxis(tangentSmooth, -axisAngle);
		XMVECTOR HeroRealUp = XMVector3TransformNormal(HeroUpBase, twistMatrix);

		// Жесткая финальная ортогонализация всей тройки осей
		HeroRealUp = XMVector3Normalize(XMVectorSubtract(HeroRealUp, tangentSmooth * XMVectorGetX(XMVector3Dot(HeroRealUp, tangentSmooth))));
		XMVECTOR HeroRight = XMVector3Normalize(XMVector3Cross(HeroRealUp, tangentSmooth));

		XMVECTOR heroForward = tangentSmooth;

		upVector = HeroRealUp;
		rightVector = HeroRight;
		forwardVector = heroForward;
		pos = posOnLine;
		if (railStepTimeLeft > 0.0f)
		{
			railStepTimeLeft = max(0.0f, railStepTimeLeft - deltaTime);
			const float tLeft = railStepTimeLeft / RailStepDuration;
			pos += railStepOffset * (tLeft * tLeft * (3.0f - 2.0f * tLeft));
		}

		if (leavesRail)
		{
			lastLineIndex = lineIndex;
			fellOffLine = true;

			BeginRailEndFlight(tangentSmooth);
			ProcessGravity(remainingDistance / fabsf(speed));
		}

		Object::heroOnRails = getHeroOnRailsMatrix(heroForward, HeroRealUp, HeroRight);
		if (leavesRail) Object::heroOnRails.r[3] = XMVectorSetW(pos, 1.0f);
	}

	struct {
		float Time = 0;
		float Speed = 0;
		float Accel = .1;

		void Process()
		{
			if (GetAsyncKeyState('Q'))
			{
				Speed += Accel;
			}

			if (GetAsyncKeyState('E'))
			{
				Speed -= Accel;
			}

			Speed *= .9;
			Time += Speed;

		}

	} pathControl;

	//std::vector<std::pair<float4, float4>> rays;
	bool aiming = false;
	float bowCharge = 0.0f;
	float arrowSpeed = 25.f;
	float arrowMaxDistance = 100.f;

	bool blocking = false;

	struct arrow {
		float4 startPosition;
		float4 position;
		float4 direction;
		float charge;
		XMMATRIX rotation;

		arrow()
			: startPosition(float4()), position(float4()), direction(float4()), charge(0), rotation(XMMatrixIdentity())
		{}

		arrow(float4 Position, float4 Direction, float Charge, XMMATRIX Rotation)
			: startPosition(Position), position(Position), direction(Direction), charge(Charge), rotation(Rotation)
		{}
	};
	std::vector<arrow> arrows;

	void ProcessAttack(float4 camPos, float4 camForward) {
		dx11::Audio::SetVolume(bowstringVoice, bowCharge);

		if (blocking) return;

		if (inputController.isLMBPressed()) {
			if (!aiming) {
				aiming = true;

				dx11::Audio::Play("Bow_draw", false, 1.0f);
				ConstBuf::interp::Animate(fov, 60, 1.5f, ConstBuf::interp::Curve::EaseOutExpo);
				ConstBuf::interp::Animate(bowCharge, 1.0f, 1.5f);

				mesh.PlayAnimation(9);
			}
		}
		else {
			if (aiming) {
				aiming = false;

				ConstBuf::interp::Animate(fov, 110, 1.5f, ConstBuf::interp::Curve::EaseOutExpo);

				mesh.StopAnimation(9);

				if (bowCharge >= 0.35f) {
					dx11::Audio::Play("Bow_shoot", false, 1.0f);
					mesh.PlayAnimation(10, 0.1f);

					collision::RayInfo ray = collision::RayInfo(camPos, camForward * arrowMaxDistance, collision::CollisionGroup::Player, true);
					collision::RaycastResult result = collision::Raycast(ray);

					float4 heroPos = V2F(pos);
					float4 direction = result.hit ? normalize(result.position - heroPos) : camForward;

					XMVECTOR Forward = XMVector3Normalize(F2V(direction));
					XMVECTOR Up = upVector;

					XMVECTOR Right = XMVector3Normalize(XMVector3Cross(Up, Forward));
					Up = XMVector3Cross(Forward, Right);

					XMMATRIX arrowRotation = XMMATRIX(
						Right,   // 1-я строка
						Up,      // 2-я строка
						Forward, // 3-я строка
						XMVectorSet(0, 0, 0, 1)
					);
					arrowRotation = XMMatrixRotationX(-PI / 2) * arrowRotation;

					arrows.push_back(arrow(heroPos, direction, bowCharge, arrowRotation));
				}

				ConstBuf::interp::DeleteExistingTween(bowCharge);
				bowCharge = 0.0f;
			}
		}
	}

	void ProcessDefense()
	{
		if (aiming) return;

		if (inputController.isRMBPressed()) {
			if (!blocking) {
				blocking = true;

				mesh.PlayAnimation(11);
				mesh.PlayAnimation(12);
			}
		}
		else {
			if (blocking) {
				blocking = false;

				mesh.StopAnimation(11);
				mesh.StopAnimation(12);
			}
		}
	}

	void ProcessArrows(Enemies::EnemySystem& enemySystem, float deltaTime)
	{
		for (auto it = arrows.begin(); it != arrows.end(); ) {
			arrow& Arrow = *it;

			float4 step = Arrow.direction * arrowSpeed * deltaTime;

			collision::SphereCastInfo ray = collision::SphereCastInfo(Arrow.position, step, 0.25f, length(step), collision::CollisionGroup::Player, true);
			collision::RaycastResult result = collision::Spherecast(ray);

			if (result.hit) {
				Enemies::Enemy* enemy = enemySystem.FindByCollider(result.collider);

				if (enemy && enemy->alive)
				{
					const float baseDamage = 20.0f;
					const float chargeDamage = 70.0f;
					float damage = baseDamage + (chargeDamage - baseDamage) * Arrow.charge;

					enemy->TakeDamage(damage);
					Log("Hit enemy, HP: " + std::to_string(enemy->health) + "\n");
				}
				else Log("Arrow hit (not enemy)\n");

				it = arrows.erase(it);
			}
			else {
				if (length(Arrow.position - Arrow.startPosition) < arrowMaxDistance) {
					Arrow.position += step;
					++it;
				}
				else {
					Log("Arrow missed\n");
					it = arrows.erase(it);
				}
			}
		}
	}

	void DrawArrows(float deltaTime) {
		for (arrow& arrow : arrows) {
			float4 p = arrow.position * 10000.f;
			Object::Mesh({
				.obj = &arrowMesh,
				.quality = 1,
				.xPos = (int)(p.x),
				.yPos = (int)(p.y),
				.zPos = (int)(p.z),
				.brightness = 9,
				.tickness = 4,
				.stencil = switcher::on,
				.zoom = -75,
				.onLineOfs = 0,
				.jumpCharge = 100,
				.deltaTime = deltaTime,
				.model = &arrow.rotation
				});
		}
	}

	void DrawBow(float deltaTime) {
		if (aiming) {
			XMMATRIX& base = mesh.model;

			// Локальный поворот за мышкой: сначала yaw (вокруг локального up),
			// затем pitch (вокруг локального right).
			// Знаки подобраны под то, как getLookMatrix считает yaw/pitch:
			// yaw растёт влево (mouseDiff), pitch растёт вниз.
			XMMATRIX lookRot = XMMatrixRotationRollPitchYaw(
				inputController.mouse.pitch,          // вокруг локальной X (right)
				-inputController.mouse.skeletonYaw,    // вокруг локальной Y (up)
				0.0f
			);

			// Применяем локальный поворот к базису персонажа (row-major: base * rot)
			XMMATRIX matrix = lookRot * base;
			matrix = LerpMatrix(bowMesh.model, matrix, 0.75f);

			float4 position = V2F(pos) + GetUpVectorFromMatrix(matrix) * 0.8f + GetLookVectorFromMatrix(matrix) * 0.9f;
			float4 p = position * 10000.f;

			bowMesh.PlayAnimation(0);

			bowMesh.model = matrix;

			Object::Mesh({
				.obj = &bowMesh,
				.quality = 1,
				.xPos = (int)(p.x),
				.yPos = (int)(p.y),
				.zPos = (int)(p.z),
				.brightness = 9,
				.tickness = 4,
				.stencil = switcher::on,
				.zoom = -75,
				.onLineOfs = 0,
				.jumpCharge = 100,
				.deltaTime = deltaTime
				//.model = &arrow.rotation
				});
		}
		else {
			bowMesh.StopAnimation(0);
		}
	}

	void DrawShield(float deltaTime) {
		if (blocking) {
			XMMATRIX& base = mesh.model;

			// Локальный поворот за мышкой: сначала yaw (вокруг локального up),
			// затем pitch (вокруг локального right).
			// Знаки подобраны под то, как getLookMatrix считает yaw/pitch:
			// yaw растёт влево (mouseDiff), pitch растёт вниз.
			XMMATRIX lookRot = XMMatrixRotationRollPitchYaw(
				inputController.mouse.pitch,          // вокруг локальной X (right)
				-inputController.mouse.skeletonYaw,    // вокруг локальной Y (up)
				0.0f
			);

			// Применяем локальный поворот к базису персонажа (row-major: base * rot)
			XMMATRIX matrix = lookRot * base;
			matrix = LerpMatrix(shieldMesh.model, matrix, 0.4f);

			float4 position = V2F(pos) + GetUpVectorFromMatrix(matrix) * 0.8f + GetLookVectorFromMatrix(matrix) * 0.9f;
			float4 p = position * 10000.f;

			shieldMesh.model = matrix;

			Object::Mesh({
				.obj = &shieldMesh,
				.quality = 1,
				.xPos = (int)(p.x),
				.yPos = (int)(p.y),
				.zPos = (int)(p.z),
				.brightness = 9,
				.tickness = 4,
				.stencil = switcher::on,
				.zoom = -75,
				.onLineOfs = 0,
				.jumpCharge = 100,
				.deltaTime = deltaTime
				//.model = &arrow.rotation
				});
		}
	}
};

hero_ hero;



struct gameCamera_ {

	float lensAngle = 100;
	float posInertion = 3;
	float rotInertion = 1;

	XMVECTOR smoothedHeroPos = XMVectorZero();
	XMVECTOR smoothedHeroRotQ = XMQuaternionIdentity();
	float railRollOffset = 0.0f;

	// Глобальные координаты камеры
	XMVECTOR finalCameraEye = XMVectorSet(0.0f, 5.0f, -25.0f, 1.0f);
	XMVECTOR finalCameraAt = XMVectorZero();
	XMVECTOR finalCameraUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);

	XMMATRIX rotationMatrix = XMMatrixIdentity();

	XMVECTOR GetWorldLookDirection() const
	{
		const float pitch = inputController.mouse.pitch;
		const float yaw = inputController.mouse.yaw;
		const XMVECTOR localLook = XMVectorSet(-cosf(pitch) * sinf(yaw), -sinf(pitch), cosf(pitch) * cosf(yaw), 0);
		return XMVector3Rotate(localLook, smoothedHeroRotQ);
	}

	void PreserveLookAfterCrossing(XMVECTOR cameraForward)
	{
		// Orbit angles are local to the rail. Express the same world view in the new frame.
		const XMMATRIX& basis = Object::heroOnRails;
		const XMVECTOR look = XMVector3Normalize(cameraForward);
		const float right = XMVectorGetX(XMVector3Dot(look, basis.r[0]));
		const float up = XMVectorGetX(XMVector3Dot(look, basis.r[1]));
		const float forward = XMVectorGetX(XMVector3Dot(look, basis.r[2]));
		// Keep the horizon continuous too. Dissipate the relative roll after the
		// transfer while allowing mouse input and the usual rail banking.
		const XMVECTOR oldUp = XMVector3Rotate(XMVectorSet(0, 1, 0, 0), smoothedHeroRotQ);
		const XMVECTOR oldRight = XMVector3Cross(oldUp, look);
		const XMVECTOR newRight = XMVector3Cross(basis.r[1], look);
		if (XMVectorGetX(XMVector3LengthSq(newRight)) > 0.000001f)
		{
			const float roll = atan2f(XMVectorGetX(XMVector3Dot(look, XMVector3Cross(newRight, oldRight))),
				XMVectorGetX(XMVector3Dot(newRight, oldRight)));
			railRollOffset = atan2f(sinf(railRollOffset + roll), cosf(railRollOffset + roll));
		}
		inputController.mouse.yaw = atan2f(-right, forward);
		const float pitchLimit = DegreesToRadians(85);
		inputController.mouse.pitch = clamp(-asinf(clamp(up, -1.0f, 1.0f)), -pitchLimit, pitchLimit);
		smoothedHeroRotQ = XMQuaternionNormalize(XMQuaternionRotationMatrix(basis));
	}

	void constBufSet(XMMATRIX viewMatrix)
	{
		// Запись в буфер констант
		ConstBuf::camera.world[0] = XMMatrixIdentity();
		ConstBuf::camera.view[0] = XMMatrixTranspose(viewMatrix);

		XMMATRIX rowMajorProj = XMMatrixPerspectiveFovLH(
			DegreesToRadians(lensAngle),
			dx11::iaspect,
			0.01f, 100.0f
		);
		ConstBuf::camera.proj[0] = XMMatrixTranspose(rowMajorProj);

		// Отправка обновленного буфера первой камеры на GPU
		ConstBuf::Update(ConstBuf::cBuffer::camera);
		ConstBuf::Set(ConstBuf::cBuffer::camera, ConstBuf::target::both);
	}

	XMMATRIX calcCameraMatrix(XMVECTOR right, XMVECTOR up, XMVECTOR forward,XMVECTOR eye )
	{
		XMMATRIX viewMatrix = XMMatrixIdentity();
		viewMatrix.r[0] = XMVectorSet(XMVectorGetX(right), XMVectorGetX(up), XMVectorGetX(forward), 0.0f);
		viewMatrix.r[1] = XMVectorSet(XMVectorGetY(right), XMVectorGetY(up), XMVectorGetY(forward), 0.0f);
		viewMatrix.r[2] = XMVectorSet(XMVectorGetZ(right), XMVectorGetZ(up), XMVectorGetZ(forward), 0.0f);
		viewMatrix.r[3] = XMVectorSet(
			-XMVectorGetX(XMVector3Dot(eye, right)),
			-XMVectorGetX(XMVector3Dot(eye, up)),
			-XMVectorGetX(XMVector3Dot(eye, forward)),
			1.0f
		);
		return viewMatrix;
	}

	void Update(float deltaTime)
	{
		float camRadius = 2.f; // Расстояние от камеры до героя

		if (hero.respawnInProgress)
		{
			camRadius = lerp(1.5, camRadius, hero.gravity.acceleratedT);
		}

		XMVECTOR heroScale, heroRotQ, heroTranslation;
		XMMatrixDecompose(&heroScale, &heroRotQ, &heroTranslation, Object::heroOnRails);

		// Позицию берем строго из физических координат героя
		heroTranslation = hero.pos;

		// Сглаживание инерции (Защита от стартовых бросков)
		if (cameraFirstFrame || hero.respawnInProgress)
		{
			smoothedHeroPos = heroTranslation;
			smoothedHeroRotQ = heroRotQ;
			railRollOffset = 0.0f;
			cameraFirstFrame = false;
		}
		else
		{
			// Используем экспоненту для независимости от FPS
			float posStep = 1.0f - ::std::exp(-posInertion * deltaTime);
			float rotStep = 1.0f - ::std::exp(-rotInertion * deltaTime);

			smoothedHeroPos = XMVectorLerp(smoothedHeroPos, heroTranslation, posStep);
			if (!hero.gravity.mode || hero.lineIndex == hero.lastLineIndex)
				smoothedHeroRotQ = XMQuaternionSlerp(smoothedHeroRotQ, heroRotQ, rotStep);
		}

		// Восстанавливаем сглаженную матрицу ориентации нити из кватерниона
		XMMATRIX mSmoothedHero = XMMatrixRotationQuaternion(smoothedHeroRotQ);
		XMVECTOR smoothedUp = mSmoothedHero.r[1];
		const float cosPitch = cosf(inputController.mouse.pitch);
		const XMVECTOR camForward = GetWorldLookDirection();
		finalCameraAt = smoothedHeroPos;
		finalCameraEye = finalCameraAt - camForward * camRadius;

		XMVECTOR camRight = XMVector3Normalize(XMVector3Cross(smoothedUp, camForward));
		if (fabsf(railRollOffset) > 0.00001f)
		{
			camRight = XMVector3Rotate(camRight, XMQuaternionRotationAxis(camForward, railRollOffset));
			railRollOffset *= ::std::exp(-rotInertion * deltaTime);
		}
		XMVECTOR exactUp = XMVector3Normalize(XMVector3Cross(camForward, camRight));
		finalCameraUp = exactUp;

		// ====================================================================
		// СДВИГ ПЕРСОНАЖА НА НИЖНЮЮ ТРЕТЬ ЭКРАНА (FRAMING OFFSET)
		// ====================================================================
		float screenOffsetY = 1.335f;

		//посадка на линию
		float landingCamAmp = .2;
		float smoothLT = pow(smoothstep(0, 1, hero.landingCoef),.5);
		screenOffsetY -= sin(PI * smoothLT*2)*(1- smoothLT) * landingCamAmp * hero.lastJumpAmpPercent;

		// если камера смотрит сверху/снизу - смещаем пивот в центр - убираем оффсет. но если игрок дивигается - возвращаем (из за инерции)
		screenOffsetY = lerp(screenOffsetY, 0, (1. - pow(abs(cosPitch), 5)) * (1 - abs(hero.speed / hero.maxSpeed)));

		XMVECTOR localScreenVerticalOffset = exactUp * screenOffsetY;

		// Смещаем точку фокуса и позицию глаза камеры параллельно вдоль экрана
		finalCameraAt = XMVectorAdd(finalCameraAt, localScreenVerticalOffset);
		finalCameraEye = XMVectorAdd(finalCameraEye, localScreenVerticalOffset);

		rotationMatrix = XMMatrixSet(
			XMVectorGetX(camRight), XMVectorGetY(camRight), XMVectorGetZ(camRight), 0.0f,
			XMVectorGetX(exactUp), XMVectorGetY(exactUp), XMVectorGetZ(exactUp), 0.0f,
			XMVectorGetX(camForward), XMVectorGetY(camForward), XMVectorGetZ(camForward), 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f
		);

		XMMATRIX viewMatrix = calcCameraMatrix(camRight, exactUp, camForward, finalCameraEye);

		constBufSet(viewMatrix);

		// Стабильное обновление speedFactor для следующего кадра
		hero.UpdateForwardInput(camForward);
	}
};

gameCamera_ gameCamera;


struct LevelEnd
{
	Object::MeshInstance mesh = Object::MeshInstance();
	collision::SphereCollider* collider;
};

LevelEnd levelEnd;




float processTimer()
{
	static double lastFrameTime = timer::frameBeginTime;
	double currentFrameTime = timer::frameBeginTime;

	float realDeltaTime = (float)(currentFrameTime - lastFrameTime) / 1000.f;
	lastFrameTime = currentFrameTime;

	if (realDeltaTime <= 0.0001f) {
		realDeltaTime = 1.0f / 60.0f;
	}

	return realDeltaTime;
}

#include "sound\tracker.h"

int precalcOfs = 0;

namespace Loop
{

	bool isPrecalc = false;
	Enemies::EnemySystem enemySystem;
	Enemies::EnemyRenderer enemyRenderer;

	float4 ToEnemyPosition(XMVECTOR value)
	{
		return { XMVectorGetX(value), XMVectorGetY(value), XMVectorGetZ(value) };
	}


	IXAudio2SourceVoice* musicVoice;
	IXAudio2SourceVoice* swarmVoice;
	void processAmbient()
	{
		float4 camPos = V2F(gameCamera.finalCameraEye);

		float minDist = 20.f;
		for (const Enemies::Enemy& enemy : enemySystem.Items()) {
			if (!enemy.alive)
				continue;

			float dist = length(float4(enemy.position.x, enemy.position.y, enemy.position.z, 0) - camPos);
			minDist = min(minDist, dist);
		}

		dx11::Audio::SetVolume(musicVoice, clamp((minDist - 10.f) / 10.f, 0.f, 1.f) * 0.3);
		dx11::Audio::SetVolume(swarmVoice, 1.f - minDist / 20.f);
	}

	void Precalc()
	{
		InputAsm::Set({topology::triList});
		ConstBuf::Update(ConstBuf::cBuffer::global);

		for (int i = 1 ;i < 4; i++) { 
			ConstBuf::Set((ConstBuf::cBuffer)i,ConstBuf::target::both); 
		}

		isPrecalc = true;
		precalcOfs = cmdCounter;
	}

	void frameConst()
	{
		ConstBuf::frame = {
			.time = XMFLOAT4{ (float)(timer::frameBeginTime * .01) ,(float)timer::timeCursor / SAMPLES_IN_FRAME,0,0},
			.aspect = XMFLOAT4{dx11::aspect,dx11::iaspect, 0, 0}
		};

		ConstBuf::Update(ConstBuf::cBuffer::frame);
	}

	namespace cameraMan {

		cmd(run)
		{
			reflect;
			BasicCam::setCamKey({
				.camTime = 0,
				.camType = keyType::slide,
				.eye_x = 9930,
				.eye_y = 222,
				.eye_z = 71222,
				.at_x = 756,
				.at_y = 0,
				.at_z = 0,
				.up_x = 0,
				.up_y = 254,
				.up_z = -17,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});

			BasicCam::setCamKey({
				.camTime = 615,
				.camType = keyType::slide,
				.eye_x = -5610,
				.eye_y = -1158,
				.eye_z = -22856,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -7,
				.up_y = 253,
				.up_z = 24,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = -3,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});

			BasicCam::processCam();
			
		}
	}

	void Compose()
	{
		RenderTarget::Set({texture::mainRT,0});

		BlendMode::Set({
			.mode = blendmode::off,
			.op = blendop::add
		});

		ps::output.textures.screen = texture::pBuf;
		ps::output.textures.screenMid = texture::pBufMid;
		ps::output.textures.screenLow = texture::pBufLow;
		ps::output.samplers = {
				.sam1Filter = filter::linear,
				.sam1AddressU = addr::wrap,
				.sam1AddressV = addr::wrap
		};

		vs::quad.set();
		ps::output.set();

		Drawer::NullDrawer({1,1});
	}

	void scene1()
	{
		BasicCam::camPass = false;
		BasicCam::camCounter = 0;

		if (!isPrecalc)
		{
			Precalc();
		}

		cmdCounter = precalcOfs;

		frameConst();

		InputAsm::Set({topology::triList});

		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
		});


		DepthBuf::Mode({ depthmode::off });

		Culling::Set({cullmode::back});
		
		//cameraMan::run({});

		int Dur = 20;
		int t = timer::timeCursor / SAMPLES_IN_FRAME /FRAMES_PER_SECOND/Dur;

		switch (t)
		{
		case 0:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 57,
				.eye_y = 1236,
				.eye_z = -1975,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -3,
				.up_y = 216,
				.up_z = 135,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -110,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
				});
			BasicCam::processCam();


			Object::Zenith({.quality = 1});
			break;
		case 1:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -1086,
				.eye_y = -1198,
				.eye_z = -499,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -163,
				.up_y = 180,
				.up_z = -75,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 70,
				.slide_z = -60,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Saggitarius({ .quality = 1 });
			break;
		case 2:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 4,
				.eye_y = 3800,
				.eye_z = 79,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 14,
				.up_y = -5,
				.up_z = 254,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 310,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();

			Object::Crab({ .quality = 1 });
			break;
		case 3:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -1926,
				.eye_y = -1960,
				.eye_z = 3342,
				.at_x = 0,
				.at_y = 115,
				.at_z = 0,
				.up_x = -29,
				.up_y = 248,
				.up_z = 51,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 40,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 1,
				.fly_z = -2,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Aries({ .quality = 1 });
			break;
		case 4:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 2360,
				.eye_y = -2052,
				.eye_z = -402,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 163,
				.up_y = 193,
				.up_z = -27,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -211,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Scorpio({ .quality = 1 });
			break;
		case 5:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 1015,
				.eye_y = -2195,
				.eye_z = 1015,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 150,
				.up_y = 139,
				.up_z = 150,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 250,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::LeoBigStar({ .quality = 1 });
			break;
		case 6:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -2462,
				.eye_y = -4185,
				.eye_z = 762,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -207,
				.up_y = 133,
				.up_z = 64,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -120,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Virgo({ .quality = 1 });
			break;
		case 7:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 644,
				.eye_y = 1711,
				.eye_z = 940,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 119,
				.up_y = -141,
				.up_z = 175,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -50,
				.axisType = camAxis::global,
				.fly_x = 3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Capri({ .quality = 1 });
			break;
		case 8:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 57,
				.eye_y = -136,
				.eye_z = -1975,
				.at_x = 0,
				.at_y = 222,
				.at_z = 0,
				.up_x = -3,
				.up_y = 216,
				.up_z = 135,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -416,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
				});
			BasicCam::processCam();
			Object::Taurus({ .quality = 1 });
			//
			break;
		case 9:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 22,
				.eye_y = -958,
				.eye_z = -2169,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 1,
				.up_y = 233,
				.up_z = -102,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Libra({ .quality = 1 });
			break;
		case 10:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 622,
				.eye_y = -1022,
				.eye_z = -1822,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 38,
				.up_y = 225,
				.up_z = -113,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -40,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Aquarius({ .quality = 1 });
			break;
		case 11:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -1357,
				.eye_y = 1027,
				.eye_z = -2163,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -50,
				.up_y = -236,
				.up_z = -80,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = 3,
				.fly_y = 0,
				.fly_z = 10,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Fish({ .quality = 1 });
			break;
		case 12:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 57,
				.eye_y = 1236,
				.eye_z = -1975,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -3,
				.up_y = 216,
				.up_z = 135,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 10,
				.jitter = 0
				});
			BasicCam::processCam();
			Object::Twins({ .quality = 1 });
			break;
		}


		Compose();

	}

	void scene2()
	{
		BasicCam::camPass = false;
		BasicCam::camCounter = 0;

		if (!isPrecalc)
		{
			Precalc();
		}

		cmdCounter = precalcOfs;

		frameConst();

		InputAsm::Set({ topology::triList });

		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});


		DepthBuf::Mode({ depthmode::off });

		Culling::Set({ cullmode::back });

		//cameraMan::run({});

		int Dur = 20;
		int t = timer::timeCursor / SAMPLES_IN_FRAME / FRAMES_PER_SECOND / Dur;

		switch (t)
		{
		case 0:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 3,
				.eye_y = -1096,
				.eye_z = 2,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -193,
				.up_y = 0,
				.up_z = -165,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 10,
				.slide_z = -280,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 2,
				.jitter = 0
			});
			BasicCam::processCam();


			Object::Zenith({.quality = 1});
			break;
		case 1:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 26,
				.eye_y = 3002,
				.eye_z = 41,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 138,
				.up_y = 0,
				.up_z = 214,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 160,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = -3,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Saggitarius({ .quality = 1 });
			break;
		case 2:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 4,
				.eye_y = 3800,
				.eye_z = 79,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 14,
				.up_y = -5,
				.up_z = 254,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 437,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();

			Object::Crab({ .quality = 1 });
			break;
		case 3:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -170,
				.eye_y = 3689,
				.eye_z = -259,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 139,
				.up_y = 21,
				.up_z = 212,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 440,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Aries({ .quality = 1 });
			break;
		case 4:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 526,
				.eye_y = -928,
				.eye_z = 286,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -188,
				.up_y = -138,
				.up_z = -102,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -511,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Scorpio({ .quality = 1 });
			break;
		case 5:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
				.camType = keyType::set,
				.eye_x = 1015,
				.eye_y = -2195,
				.eye_z = 1015,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 150,
				.up_y = 139,
				.up_z = 150,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -450,
				.axisType = camAxis::global,
				.fly_x = -13,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
				});
			BasicCam::processCam();
			Object::LeoBigStar({ .quality = 1 });
			break;
		case 6:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 0,
				.eye_y = 0,
				.eye_z = -11101,
				.at_x = 0,
				.at_y = 0,
				.at_z = 11110,
				.up_x = 244,
				.up_y = -71,
				.up_z = -5,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 2110,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Virgo({ .quality = 1 });
			break;
		case 7:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 49,
				.eye_y = 1120,
				.eye_z = 12,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -246,
				.up_y = 11,
				.up_z = -64,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 22,
				.slide_y = 10,
				.slide_z = -10,
				.axisType = camAxis::local,
				.fly_x = 3,
				.fly_y = -2,
				.fly_z = -3,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Capri({ .quality = 1 });
			break;
		case 8:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 49,
				.eye_y = 1120,
				.eye_z = 12,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -246,
				.up_y = 11,
				.up_z = -64,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -416,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Taurus({ .quality = 1 });
			//
			break;
		case 9:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 134,
				.eye_y = 1624,
				.eye_z = 67,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 227,
				.up_y = -23,
				.up_z = 113,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = -410,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 3,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Libra({ .quality = 1 });
			break;
		case 10:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 239,
				.eye_y = -2499,
				.eye_z = 277,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 164,
				.up_y = 37,
				.up_z = 190,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = -140,
				.axisType = camAxis::global,
				.fly_x = -3,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Aquarius({ .quality = 1 });
			break;
		case 11:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = -8,
				.eye_y = 5,
				.eye_z = -1009,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = 0,
				.up_y = 114,
				.up_z = 0,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 0,
				.axisType = camAxis::global,
				.fly_x = 1,
				.fly_y = 2,
				.fly_z = 3,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Fish({ .quality = 1 });
			break;
		case 12:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t*SAMPLES_IN_FRAME*FRAMES_PER_SECOND*Dur,
				.camType = keyType::set,
				.eye_x = 10,
				.eye_y = 5111,
				.eye_z = 0,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -254,
				.up_y = 0,
				.up_z = -21,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 710,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
			});
			BasicCam::processCam();
			Object::Twins({ .quality = 1 });
			break;
		}


		Compose();

	}

	void CheckVictoryTrigger() //check if player collides with victory trigger
	{
		if (hero.victory)
			return;

		if (hero.dead)
			return;

		if (!hero.collider)
			return;

		if (!levelEnd.collider)
			return;

		collision::CollisionResult result =
			collision::sphere_vs_sphere(
				hero.collider->position,
				hero.collider->radius,
				levelEnd.collider->position,
				levelEnd.collider->radius
			);

		if (result.collided)
		{
			hero.victory = true;

			dx11::Audio::Play("Game_Win");

			Log("PLAYER VICTORY!\n");
		}
	}

	void CheckPlayerEnemyCollisions()
	{
		if (hero.dead)
			return;

		if (!hero.collider)
			return;

		if (hero.invulnerabilityTimer > 0.0f)
			return;

		const auto& enemies = enemySystem.Items();

		for (const Enemies::Enemy& enemy : enemies)
		{
			if (!enemy.collider || enemy.contactDamage <= 0)
			{
				continue;
			}

			if (!enemy.collider->isTouchable)
				continue;

			collision::CollisionResult result =
				collision::sphere_vs_sphere(
					hero.collider->position,
					hero.collider->radius,
					enemy.collider->position,
					enemy.collider->radius
				);

			if (result.collided)
			{
				hero.TakeDamage(enemy.contactDamage);

				// Только один враг наносит урон за один кадр.
				break;
			}
		}
	}


	cmd(SetHeroParams, int accel, int maxSpeed, int autoBrake, int axisAngleAccel, int maxAxisSpeed, int changeDirSpeed,
		int jumpStartImpulse, int jumpLandingTreshold, int jumpDeAccel,  int gravitySpeed, int airSpeedAmp, int autoBrakeAxis,
		int railCaptureRadiusScale, int railAttractionSpeed)
	{
		reflect;
		float denom = 100;
		hero.accel = in.accel / denom;
		hero.maxSpeed = in.maxSpeed / denom;
		hero.autoBrake = in.autoBrake / denom;
		hero.axisAngleAccel = in.axisAngleAccel / denom;
		hero.maxAxisAngleSpeed = in.maxAxisSpeed / denom;
		hero.changeDirSpeed = in.changeDirSpeed / denom;
		hero.jumpStartImpulse = in.jumpStartImpulse / denom;
		hero.jumpLandingTreshold = in.jumpLandingTreshold / denom;
		hero.jumpDeAccel = in.jumpDeAccel / denom;
		hero.gravity.speed = in.gravitySpeed / denom;
		hero.airSpeedAmp = in.airSpeedAmp / denom;
		hero.autoBrakeAxis = in.autoBrakeAxis / denom;
		hero.railCaptureRadiusScale = max(in.railCaptureRadiusScale / denom, 0.0f);
		hero.railAttractionSpeed = max(in.railAttractionSpeed / denom, 0.0f);
	}

	cmd(SetCameraParams, int angle, int posInertion, int rotInertion)
	{
		reflect;

		float denom = 100;
		gameCamera.lensAngle = in.angle;
		gameCamera.posInertion = in.posInertion / denom;
		gameCamera.rotInertion = in.rotInertion / denom;
	}

	void scene3()
	{
		SetHeroParams({
			.accel = 351,
			.maxSpeed = 1925,
			.autoBrake = 65,
			.axisAngleAccel = 1220,
			.maxAxisSpeed = 800,
			.changeDirSpeed = 980,
			.jumpStartImpulse = 3053,
			.jumpLandingTreshold = 10,
			.jumpDeAccel = 90,
			.gravitySpeed = 88,
			.airSpeedAmp = 100,
			.autoBrakeAxis = 30,
			.railCaptureRadiusScale = 120,
			.railAttractionSpeed = 132
			});

		SetCameraParams({
			.angle = 110,
			.posInertion = 1400,
			.rotInertion = 1000
			});

		gameCamera.lensAngle = fov;

		BasicCam::camPass = false;
		BasicCam::camCounter = 0;

		if (!isPrecalc)
		{
			Precalc();
		}

		static bool loadedSounds = false;
		if (!loadedSounds) {
			loadedSounds = true;

			collision::CreateSphereCollider();

			dx11::Audio::LoadWavFile("Braking", "..//fx//projectFiles//BrakingSFX.wav");
			dx11::Audio::LoadWavFile("Run", "..//fx//projectFiles//RunSFX.wav");

			dx11::Audio::LoadOggFile("Landing", "..//fx//projectFiles//Landing.ogg");
			dx11::Audio::LoadOggFile("Step", "..//fx//projectFiles//Step.ogg");
			dx11::Audio::LoadOggFile("Jump", "..//fx//projectFiles//Jump.ogg");
			dx11::Audio::LoadOggFile("Glide", "..//fx//projectFiles//Glide.ogg");
			dx11::Audio::LoadOggFile("Character", "..//fx//projectFiles//Character.ogg");

			dx11::Audio::LoadOggFile("Swarm", "..//fx//projectFiles//Swarm.ogg");
			dx11::Audio::LoadOggFile("Bow_shoot", "..//fx//projectFiles//Bow_shoot.ogg");
			dx11::Audio::LoadOggFile("Player_hit", "..//fx//projectFiles//Player_hit.ogg");
			dx11::Audio::LoadOggFile("Bow_draw", "..//fx//projectFiles//Bow_draw.ogg");
			dx11::Audio::LoadOggFile("Swarm_hit", "..//fx//projectFiles//Swarm_hit.ogg");
			dx11::Audio::LoadOggFile("Shield_hit", "..//fx//projectFiles//Shield_hit.ogg");
			dx11::Audio::LoadOggFile("Bow_bowstring", "..//fx//projectFiles//Bow_bowstring.ogg");

			dx11::Audio::LoadOggFile("Music", "..//fx//projectFiles//Music.ogg");

			dx11::Audio::LoadOggFile("Player_Spawn", "..//fx//projectFiles//spawn_character.ogg");
			dx11::Audio::LoadOggFile("Player_Death", "..//fx//projectFiles//death_character.ogg");
			dx11::Audio::LoadOggFile("Game_Win", "..//fx//projectFiles//win_character.ogg");
		}


		cmdCounter = precalcOfs;
		frameConst();
		
		//

		//Object::initPatches(hero.pathControl.Time);

		//float deltaTime = processTimer();


		//if (GetActiveWindow() == hWnd && gameCam)
		//{

		//	//float deltaTime = processTimer();

		//	inputController.mouse.processInput();

		//	hero.Respawn();

		//	const float FIXED_DT = 1.0f / 60.0f; // Строго 16.66 мс для физики
		//	static float accumulator = 0.0f;
		//	static float smoothedCameraDT = FIXED_DT;
		//	const float EMA_SMOOTH_FACTOR = 0.15f; // Коэффициент фильтра времени

		//	accumulator += deltaTime;

		//	if (accumulator > 0.1f) accumulator = 0.1f;

		//	while (accumulator >= FIXED_DT) {

		//		if (!hero.dead && !hero.victory) {
		//			hero.pathControl.Process();
		//			hero.ProcessMove(FIXED_DT);
		//			hero.ProcessJump(FIXED_DT);

		//			hero.ProcessAttack(V2F(gameCamera.finalCameraEye), V2F(XMVector3Normalize(XMVectorSubtract(gameCamera.finalCameraAt, gameCamera.finalCameraEye))));
		//			hero.ProcessDefense();
		//			hero.ProcessArrows(enemySystem, deltaTime);

		//			if (hero.gravity.mode)
		//			{
		//				hero.ProcessGravity(FIXED_DT, gameCamera.finalCameraAt - gameCamera.finalCameraEye);
		//				hero.OrientHeroTowardsLineInAir(FIXED_DT);
		//			}
		//			else
		//			{
		//				hero.UpdateHeroOnLine(FIXED_DT);
		//			}

		//			hero.processLanding(FIXED_DT);
		//		}

		//		// NEW
		//		hero.UpdateCollider();
		//		hero.UpdateDamageState(FIXED_DT);

		//		enemySystem.Update(FIXED_DT, hero.collider, hero);

		//		CheckVictoryTrigger();
		//		CheckPlayerEnemyCollisions();

		//		//enemySystem.Update(FIXED_DT, hero.collider);
		//		gameCamera.Update(FIXED_DT);

		//		processAmbient();

		//		accumulator -= FIXED_DT;
		//	}

		//	ConstBuf::interp::UpdateTweens(deltaTime);
		//	collision::UpdateColliders();

		//	float alpha = accumulator / FIXED_DT;
		//	alpha = ::std::clamp(alpha, 0.0f, 1.0f);
		//	//TODO: implement characters and camera matrix interpolation (render only)
		//}

				// 1. Вызываем initPatches ОДИН РАЗ ЗА КАДР (как было изначально)
		Object::initPatches(hero.pathControl.Time);

		float deltaTime = processTimer();

		#if PLATFORM_UI_DEMO
		const int spawnLine = Object::firstStarLine + Object::START_STAR;
		if (spawnLine >= 0 && spawnLine < Object::starLineList.lineCount)
		{
			const float starRadius = Object::starLineList.line[spawnLine].basePoint[0].w;
			const XMVECTOR npcPosition = F2V(Object::GetStarPos(Object::START_STAR))
				+ XMVectorSet(starRadius + 2.0f, 2.0f, 0.0f, 0.0f);
			GameUI::npcInteraction.Initialize(npcPosition);
		}
		#endif
		const bool uiWasOpen = gameUiCapturesInput;
		GameUI::ui.BeginFrame(hWnd);
		#if PLATFORM_UI_DEMO
		GameUI::npcInteraction.Update(hWnd, gameCam, hero.pos, !hero.dead && !hero.victory);
		#endif
		GameUI::ui.Update();
		if (uiWasOpen != gameUiCapturesInput)
		{
			inputController.mouse.isInitialized = false;
		}
		if (!uiWasOpen && gameUiCapturesInput && hero.aiming)
		{
			ConstBuf::interp::DeleteExistingTween(fov);
			fov = 110.0f;
			hero.mesh.StopAnimation(9);
			dx11::Audio::SetVolume(hero.bowstringVoice, 0.0f);
		}
		if (gameUiCapturesInput)
		{
			deltaTime = 0.0f;
			inputController.jumpKeyIsDown = false;
			hero.isCharging = false;
			hero.chargeTimer = 0.0f;
			hero.jumpChargeProgress = 1.0f;
			hero.aiming = false;
			ConstBuf::interp::DeleteExistingTween(hero.bowCharge);
			hero.bowCharge = 0.0f;
		}

		if (GetActiveWindow() == hWnd && gameCam && !gameUiCapturesInput)
		{
			inputController.mouse.processInput();
			hero.Respawn();
			const bool spawning = hero.respawnInProgress;

			const float FIXED_DT = 1.0f / 60.0f;
			static float accumulator = 0.0f;

			accumulator += deltaTime;
			if (accumulator > 0.1f) accumulator = 0.1f;

			// --- ФИКСИРОВАННЫЙ ШАГ (ТОЛЬКО ФИЗИКА) ---
			while (accumulator >= FIXED_DT) {
				if (!hero.dead && !hero.victory) {
					hero.pathControl.Process();
					if (!hero.gravity.mode) hero.UpdateForwardInput(gameCamera.GetWorldLookDirection());

					hero.ProcessDash(gameCamera.rotationMatrix);
					hero.ProcessMove(FIXED_DT);
					hero.ProcessJump(FIXED_DT);

					hero.ProcessAttack(V2F(gameCamera.finalCameraEye), V2F(XMVector3Normalize(XMVectorSubtract(gameCamera.finalCameraAt, gameCamera.finalCameraEye))));
					hero.ProcessDefense();
					hero.ProcessArrows(enemySystem, FIXED_DT);

					// Гравитацию и прыжки оставляем в фиксед-шаге
					if (hero.gravity.mode)
					{
						hero.ProcessGravity(FIXED_DT, gameCamera.finalCameraAt - gameCamera.finalCameraEye);
						hero.OrientHeroTowardsLineInAir(FIXED_DT);
					}
					// ВНИМАНИЕ: UpdateHeroOnLine(FIXED_DT) мы ОТСЮДА УБРАЛИ

					hero.processLanding(FIXED_DT);
				}

				hero.UpdateCollider();
				hero.UpdateDamageState(FIXED_DT);

				enemySystem.Update(FIXED_DT, hero.collider, hero);

				CheckVictoryTrigger();
				CheckPlayerEnemyCollisions();

				// Камеру тоже убрали отсюда
				// gameCamera.Update(FIXED_DT); 

				processAmbient();

				accumulator -= FIXED_DT;
			}

			// --- ПЕРЕМЕННЫЙ ШАГ (РЕНДЕР И РЕЛЬС) ---
			// Обновляем позицию на рельсе с частотой кадров, чтобы совпадало с initPatches
			if (!hero.dead && !hero.victory)
			{
				const XMVECTOR look = gameCamera.GetWorldLookDirection();
				bool changedRailFrame = !spawning && !hero.gravity.mode && hero.lineIndex != hero.lastLineIndex;
				if (!hero.gravity.mode)
				{
					const int moveInput = (inputController.isForwardPressed() ? 1 : 0) -
						(inputController.isBackwardPressed() ? 1 : 0);
					const XMVECTOR oldForwardInput = hero.lineTangent * sign(hero.speedFactor);
					if (hero.TrySwitchAtCrossing(look * (float)moveInput, deltaTime))
					{
						changedRailFrame = true;
						// Looking across a parallel gap gives no forward/backward sign.
						const float oldForwardOnTarget = XMVectorGetX(XMVector3Dot(oldForwardInput, hero.lineTangent));
						hero.speedFactor = fabsf(oldForwardOnTarget) > 0.05f ? oldForwardOnTarget : 0.0f;
					}
					hero.UpdateHeroOnLine(deltaTime);
				}
				if (changedRailFrame) gameCamera.PreserveLookAfterCrossing(look);
				hero.mesh.model = inputController.mouse.getLookMatrix(Object::heroOnRails, hero.upVector,
					deltaTime, hero.changeDirSpeed, hero.mesh, changedRailFrame, hero.speedFactor);
			}

			// Камеру обновляем каждый кадр, чтобы сглаживание было плавным
			gameCamera.Update(deltaTime);

			ConstBuf::interp::UpdateTweens(deltaTime);
			collision::UpdateColliders();
		}

		if (!isPrecalc)
		{
			Precalc();
		}

		cmdCounter = precalcOfs;
		frameConst();


		//---------
		//RENDERING
		//---------

		InputAsm::Set({ topology::triList });
		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});
		DepthBuf::Mode({ depthmode::off });
		Culling::Set({ cullmode::back });

		//cameraMan::run({});

		int Dur = 20;
		int t = timer::timeCursor / SAMPLES_IN_FRAME / FRAMES_PER_SECOND / Dur;

		BasicCam::camCounter = 0;
		BasicCam::setCamKey({
			.camTime = 0 * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
			.camType = keyType::set,
			.eye_x = 43,
			.eye_y = -52,
			.eye_z = 1000,
			.at_x = 0,
			.at_y = 0,
			.at_z = 0,
			.up_x = 0,
			.up_y = 100,
			.up_z = 0,
			.angle = 100,
			.sType = sliderType::follow,
			.slide_x = 0,
			.slide_y = 0,
			.slide_z = 0,
			.axisType = camAxis::global,
			.fly_x = -18,
			.fly_y = 0,
			.fly_z = 0,
			.jitter = 0
			});

		if (!gameCam) BasicCam::processCam();

		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		DepthBuf::Clear({});

		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		RenderTarget::Set({ texture::pBuf,0 });


		// --- ЗАГРУЗКА МОДЕЛИ --- //
		static bool sceneInitialized = false;
		if (!sceneInitialized)
		{
			//ConstBuf::LoadObj("..//fx//projectFiles//A-Pose.glb");
			//Object::MeshPtr = nullptr;

			Object::MeshAsset* heroMeshAsset = new Object::MeshAsset;
			Object::MeshAsset* arrowMeshAsset = new Object::MeshAsset;
			Object::MeshAsset* sphereMeshAsset = new Object::MeshAsset;
			Object::MeshAsset* bowMeshAsset = new Object::MeshAsset;
			Object::MeshAsset* shieldMeshAsset = new Object::MeshAsset;

			heroMeshAsset->LoadGeometry("..//fx//projectFiles//A-Pose.glb");
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Aspid_Idle_Polish.glb", true); // 1 Бездействие
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Jump_start.glb", true); // 2 Присяд
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Roling_Aspid.glb", true); // 3 Ходьба
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Roling_Aspid.glb", true); // 4 Бег
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Soaring_Aspid_Polish.glb", true); // 5 Падение
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Braking.glb", true); // 6 Торможение
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//TurnAroundRight.glb", true); // 7 Разворот через правое плечо
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Sliding.glb", true); // 8 Скольжение
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Bow_holding.glb", true); // 9 Удержание лука
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Bow_shot.glb", true); // 10 Выстрел из лука
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Shield_Block_Start_Aspid.glb", true); // 11 Начало блока
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Shield_Block_Hold_Aspid.glb", true); // 12 Удержание блока
			heroMeshAsset->LoadAnimationFile("..//fx//projectFiles//Walk_Aspid_2.glb", true); // 13 Бег с скольжением

			arrowMeshAsset->LoadGeometry("..//fx//projectFiles//Arrow.glb");
			sphereMeshAsset->LoadGeometry("..//fx//projectFiles//Sphere.glb");
			bowMeshAsset->LoadGeometry("..//fx//projectFiles//Bow_anim_hold.glb");
			shieldMeshAsset->LoadGeometry("..//fx//projectFiles//Shield2.glb");

			hero.mesh.Attach(heroMeshAsset);
			hero.bowMesh.Attach(bowMeshAsset);
			hero.shieldMesh.Attach(shieldMeshAsset);
			hero.arrowMesh.Attach(arrowMeshAsset);
			levelEnd.mesh.Attach(sphereMeshAsset);

			hero.mesh.playStates[0].isPlaying = false;

			hero.mesh.playStates[1].looped = true;

			hero.mesh.playStates[2].speed = 0.0f;
			hero.mesh.playStates[2].weight = 100000.0f;

			hero.mesh.playStates[3].speed = 0.1f;
			hero.mesh.playStates[3].looped = true;

			hero.mesh.playStates[4].speed = 0.2f;
			hero.mesh.playStates[4].looped = true;

			hero.mesh.playStates[5].looped = true;
			hero.mesh.playStates[5].speed = 0.1f;

			hero.mesh.playStates[6].speed = 0.0f;
			hero.mesh.playStates[6].weight = 10000.0f;

			hero.mesh.playStates[7].speed = 0.0f;
			hero.mesh.playStates[7].weight = 10000000.0f;

			hero.mesh.playStates[8].speed = 0.0f;
			hero.mesh.playStates[8].weight = 10000.0f;

			hero.mesh.playStates[9].weight = 100000000.0f;
			hero.mesh.playStates[9].speed = 0.25f;
			hero.mesh.playStates[9].looped = true;

			hero.mesh.playStates[10].weight = 100000000.0f;

			hero.mesh.playStates[11].weight = 1000000000.0f;
			hero.mesh.playStates[11].speed = 0.5f;

			hero.mesh.playStates[12].weight = 100000000.0f;
			hero.mesh.playStates[12].speed = 0.5f;
			hero.mesh.playStates[12].looped = true;

			hero.mesh.playStates[13].weight = 100000000.0f;
			hero.mesh.playStates[13].speed = 1000.0f;
			hero.mesh.playStates[13].looped = true;

			hero.bowMesh.playStates[0].looped = true;
			hero.bowMesh.playStates[0].speed = 0.4f;

			enemySystem.ResetRandomOnLines();


			//блок для спавна в звезде
			//float4 qp = Object::GetStarPos(Object::Queen_STAR);
			//const float QUEEN_SPAWN_OFFSET = 5.0f;   
			//qp.y += QUEEN_SPAWN_OFFSET*2;
			//qp.x += QUEEN_SPAWN_OFFSET;
			//qp.z += QUEEN_SPAWN_OFFSET;
			//блок для спавна на линии
			int queenLine = -1;
			float4 qp = Object::GetPathPointBetweenStars(4, 14, 0.5f, &queenLine);   // звёзды 5 и 15
			qp.y += 2.0f;
			//
			enemySystem.InitializeQueen(qp);
			//enemySystem.InitializeQueen(float4(-96, -206, -163));
				
			enemyRenderer.Load(enemySystem);

			levelEnd.collider = collision::CreateSphereCollider();
			levelEnd.collider->collisionGroup = collision::CollisionGroup::Enemy;
			levelEnd.collider->position = float4(-96, -210, -163);

			hero.glideVoice = dx11::Audio::Play("Glide", true, 0.0f);
			hero.idleVoice = dx11::Audio::Play("Character", true, 0.0f);
			hero.bowstringVoice = dx11::Audio::Play("Bow_bowstring", true, 0.0f);
			swarmVoice = dx11::Audio::Play("Swarm", true, 0.0f);
			musicVoice = dx11::Audio::Play("Music", true, 0.3f);

			sceneInitialized = true;
		}
		// ----- //

		enemyRenderer.RenderDepth(enemySystem, V2F(gameCamera.finalCameraEye), deltaTime);


		if (!hero.dead) {

			float heroHP = 0.0f;

			if (hero.maxHealth > 0.0f)
				heroHP = hero.health / hero.maxHealth;

			heroHP = (std::max)(0.0f, (std::min)(1.0f, heroHP));

			if (heroHP >= 0.75f)
			{
				// 100% голубой -> 75% жёлтый
				float t = (1.0f - heroHP) / 0.25f;

				hero.mesh.color = float4(
					t,
					1.0f,
					1.0f - t,
					1.0f
				);
			}
			else if (heroHP >= 0.50f)
			{
				// 75% жёлтый -> 50% оранжевый
				float t = (0.75f - heroHP) / 0.25f;

				hero.mesh.color = float4(
					1.0f,
					1.0f - 0.5f * t,
					0.0f,
					1.0f
				);
			}
			else if (heroHP >= 0.25f)
			{
				// 50% оранжевый -> 25% красный
				float t = (0.50f - heroHP) / 0.25f;

				hero.mesh.color = float4(
					1.0f,
					0.5f * (1.0f - t),
					0.0f,
					1.0f
				);
			}
			else
			{
				// 25% красный -> 0% чёрный
				float t = heroHP / 0.25f;

				hero.mesh.color = float4(
					t,
					0.0f,
					0.0f,
					1.0f
				);
			}
			

			float4 p = V2F(hero.pos * 10000.);
			Object::Mesh({
				.obj = &hero.mesh,
				.quality = 1,
				.xPos = (int)(p.x),
				.yPos = (int)(p.y),
				.zPos = (int)(p.z),
				.brightness = 9,
				.tickness = 4,
				.stencil = switcher::on,
				.zoom = -75,
				.onLineOfs = (int)hero.yOffset,
				.jumpCharge = 100,
				.deltaTime = deltaTime
				});
		}
		hero.DrawShield(deltaTime);
		hero.DrawBow(deltaTime);
		hero.DrawArrows(deltaTime);

		enemyRenderer.RenderColor(enemySystem, V2F(gameCamera.finalCameraEye), deltaTime);

		float4 p = levelEnd.collider->position * 10000.f;
		Object::Mesh({
			.obj = &levelEnd.mesh,
			.quality = 1,
			.xPos = (int)(p.x),
			.yPos = (int)(p.y),
			.zPos = (int)(p.z),
			.brightness = 9,
			.tickness = 4,
			.stencil = switcher::on,
			.zoom = -75,
			.onLineOfs = 0,
			.jumpCharge = 100,
			.deltaTime = deltaTime
			});

		/*for (std::pair<float4, float4>& ray : hero.rays) {
			Object::RayHit({
				.pos1 = ray.first,
				.pos2 = ray.second
				});
		}*/

		//.jumpCharge = (int)(hero.jumpChargeProgress*100.)

		//hero.mesh.model = XMMatrixTranspose(XMMatrixIdentity());

		/*Object::BossMesh.Load("..//fx//projectFiles//edged.obj");
		Object::MeshPtr = &Object::BossMesh;
		Object::Mesh({
			.quality = 1,
			.xPos = 0,
			.yPos = 0,
			.zPos = 0,
			.brightness = 114,
			.tickness = 2,
			.stencil = switcher::on,
			.zoom = 100
			});*/
				

		Object::hero_pos = V2F(hero.pos);
		
		Object::Girl({
				.quality = 1,
				.xPos = 0,
				.yPos = 0,
				.zPos = 0,
				.brightness = 19,
				.tickness = 2,
				.stencil = switcher::on
			});


		Compose();
		#if PLATFORM_UI_DEMO
		GameUI::npcInteraction.Render();
		#endif

	}

	void scene4()
	{
		BasicCam::camPass = false;
		BasicCam::camCounter = 0;

		if (!isPrecalc)
		{
			Precalc();
		}

		cmdCounter = precalcOfs;

		frameConst();

		InputAsm::Set({ topology::triList });

		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});


		DepthBuf::Mode({ depthmode::off });

		Culling::Set({ cullmode::back });

		//cameraMan::run({});

		int Dur = 20;
		int t = timer::timeCursor / SAMPLES_IN_FRAME / FRAMES_PER_SECOND / Dur;

		
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
				.camType = keyType::set,
				.eye_x = 10,
				.eye_y = 5111,
				.eye_z = 0,
				.at_x = 0,
				.at_y = 0,
				.at_z = 0,
				.up_x = -254,
				.up_y = 0,
				.up_z = -21,
				.angle = 100,
				.sType = sliderType::follow,
				.slide_x = 0,
				.slide_y = 0,
				.slide_z = 710,
				.axisType = camAxis::global,
				.fly_x = 0,
				.fly_y = 0,
				.fly_z = 0,
				.jitter = 0
				});
			BasicCam::processCam();
			Object::Twins({ .quality = 1 });
			//break;
		


		Compose();

	}

	void ProcessTrack()
	{
		if (!isPrecalc)
		{
			Precalc();
		}

		cmdCounter = precalcOfs;

		frameConst();
		
		RenderTarget::Set({texture::mainRT,0});
		RenderTarget::Clear({ 11, 11, 11, 255 });
		DepthBuf::Clear({});
		tracker::Music();
			
	}


	void mainLoop()
	{
		scene3();
		//track__();

	}

}
