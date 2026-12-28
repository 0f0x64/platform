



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

// Keep the initial difference in local space. Banking and mouse motion can
// continue during a transfer without choosing a new half-turn every frame.
struct RailTurn
{
	// A stalled frame must not consume a transfer in one render.
	static constexpr float maxFrameTime = 1.0f / 30.0f;
	bool firstFrame = false;
	XMVECTOR offset = XMQuaternionIdentity();
	float elapsed = 0.0f;
	float duration = 0.0f;
	float startSlope = 0.0f;

	void Begin(XMVECTOR before, XMVECTOR after, float halfTurnSeconds,
		XMVECTOR angularVelocity, float landingDuration = 0.0f)
	{
		offset = XMQuaternionNormalize(XMQuaternionMultiply(before, XMQuaternionConjugate(after)));
		if (XMVectorGetW(offset) < 0.0f) offset = -offset;
		const float halfSine = XMVectorGetX(XMVector3Length(offset));
		const float angle = 2.0f * atan2f(halfSine, XMVectorGetW(offset));
		duration = max(0.18f, halfTurnSeconds * angle / PI);
		elapsed = 0.0f;
		startSlope = 0.0f;

		// Project the last visible angular velocity onto the remaining arc.
		// The offset goes from target to source, hence the minus sign.
		const float speed = halfSine > 0.00001f
			? -XMVectorGetX(XMVector3Dot(angularVelocity, offset)) / halfSine : 0.0f;
		if (speed > 0.0f)
		{
			// Give an ongoing roll enough time to brake. At a normalized
			// slope of 1.5 the cubic starts with zero acceleration.
			const float brakeTime = min(0.42f, 1.5f * angle / speed);
			duration = max(duration, landingDuration > 0.0f ? landingDuration : brakeTime);
			startSlope = speed * duration / angle;
		}
		firstFrame = startSlope == 0.0f;
	}

	float Weight() const
	{
		if (elapsed >= duration) return 0.0f;
		const float t = elapsed / duration;
		// With only a few degrees left the cubic would overshoot. A power
		// curve preserves the actual incoming rate and still ends at rest.
		if (startSlope > 3.0f) return powf(1.0f - t, startSlope);
		// Cubic Hermite reduces to inverted smoothstep for a turn from rest.
		return (1.0f - t) * (1.0f - t) * (1.0f + (2.0f - startSlope) * t);
	}

	XMVECTOR Apply(XMVECTOR target) const
	{
		if (elapsed >= duration) return target;
		return XMQuaternionMultiply(XMQuaternionSlerp(XMQuaternionIdentity(), offset, Weight()), target);
	}

	void Advance(float dt)
	{
		// Only a turn starting from rest should hold its initial pose.
		if (!firstFrame) elapsed = min(duration, elapsed + clamp(dt, 0.0f, maxFrameTime));
		firstFrame = false;
	}
};

// The crossing remains selectable until the actual contact tick. Round the
// visible path on both sides of the node, including the camera's follow target.
struct RailCorner
{
	XMVECTOR bend = XMVectorZero();
	XMVECTOR offset = XMVectorZero();
	XMVECTOR releasedOffset = XMVectorZero();
	float release = 0.0f;
	float radius = 0.0f;
	float distance = 0.0f;
	float travelSpeed = 0.0f;
	XMVECTOR outward = XMVectorZero();
	XMVECTOR exitUp = XMVectorZero();
	bool backward = false;
	bool approaching = false;
	bool aimed = false;

	void Cancel()
	{
		// Keep the current position when changing the exit or releasing W.
		// Ease the unused displacement back into the new path.
		releasedOffset = offset;
		release = 1.0f;
		radius = 0.0f;
	}

	void Aim(XMVECTOR incoming, XMVECTOR outgoing, XMVECTOR up, float ahead, float extent, float speed)
	{
		const XMVECTOR turn = outgoing - incoming;
		if (ahead < 0.0f || ahead > extent || XMVectorGetX(XMVector3LengthSq(turn)) < 0.000001f) return;
		// If the player chooses a different exit late, use only the room
		// still available. Never teleport to the midpoint of a full curve.
		if (!approaching || XMVectorGetX(XMVector3LengthSq(turn - bend)) > 0.01f)
		{
			if (radius > 0.0f) Cancel();
			radius = ahead;
		}
		outward = outgoing;
		exitUp = up;
		bend = turn;
		travelSpeed = speed;
		distance = -ahead;
		aimed = true;
	}

	XMVECTOR Offset(float step)
	{
		if (approaching && !aimed) Cancel();
		aimed = false;
		if (radius > 0.0f) distance += travelSpeed * step;
		if (distance >= radius) radius = 0.0f;
		approaching = distance < -0.001f && radius > 0.0f;
		offset = XMVectorZero();
		if (radius > 0.0f)
		{
			// Quadratic Bezier with the crossing as control point. Its
			// endpoint velocities match both rails; neither axis overshoots.
			const float remaining = radius - fabsf(distance);
			offset = bend * (remaining * remaining / (4.0f * radius));
		}
		if (release > 0.0f)
		{
			release = max(0.0f, release - step / 0.14f);
			offset += releasedOffset * (release * release * (3.0f - 2.0f * release));
		}
		return offset;
	}
};

struct inputController_ {

	struct {
		float yaw = 0.0f;
		float pitch = 0.0f;
		float sensitivity = 0.0015f;
		bool isInitialized = false;
		float skeletonYaw = 0.0f;

		void releaseCursor(bool forceShow = false)
		{
			if (isInitialized)
			{
				isInitialized = false;
				if (forceShow)
				{
					ShowCursor(TRUE);
				}
			}
		}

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
		RailTurn railTurn;
		XMVECTOR anticipatedFacing = XMVectorZero();
		XMVECTOR airAngularVelocity = XMVectorZero();

		XMMATRIX getLookMatrix(
			XMMATRIX rowMajorRot,
			XMVECTOR HeroRealUp,
			float deltaTime,
			float heroChangeDirSpeed,
			Object::MeshInstance& mesh,
			bool changedRailFrame = false,
			float forwardInputOnRail = 0.0f,
			bool turningInAir = false,
			float landingDuration = 0.0f,
			const RailCorner* corner = nullptr)
		{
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

			const float turnThreshold = XMConvertToRadians(92.9f);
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
				frame += deltaTime * 60.0f;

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
			// Start the body turn with the visible arc, without rotating the
			// camera or committing the branch early. At the node the new frame
			// already points at this exit, so continue the same turn.
			const bool steering = corner && corner->approaching;
			if (steering)
			{
				result.r[1] = corner->exitUp;
				result.r[2] = corner->backward ? -corner->outward : corner->outward;
				result.r[0] = XMVector3Cross(result.r[1], result.r[2]);
			}
			bool startTurn = changedRailFrame;
			if (steering || !XMVector3Equal(anticipatedFacing, XMVectorZero()))
				startTurn = XMVectorGetX(XMVector3Dot(anticipatedFacing, result.r[2])) < 0.9999f;
			anticipatedFacing = steering ? result.r[2] : XMVectorZero();
			if (startTurn || steering || railTurn.elapsed < railTurn.duration)
			{
				const XMVECTOR target = XMQuaternionNormalize(XMQuaternionRotationMatrix(result));
				if (startTurn)
				{
					const float bank = XMVectorGetX(XMVector3Dot(mesh.model.r[1], result.r[1]));
					railTurn.Begin(XMQuaternionRotationMatrix(mesh.model), target, bank < 0.0f ? 0.62f : 0.46f,
						airAngularVelocity, landingDuration);
					if (steering)
					{
						const float toCenter = corner->radius / corner->travelSpeed;
						railTurn.duration = clamp(2.0f * toCenter, 0.15f, 0.24f);
						// At high speed the visible arc may be shorter than the
						// minimum body turn. Center it without a large first step.
						railTurn.elapsed = clamp(0.5f * railTurn.duration - toCenter, 0.0f, 0.012f);
					}
				}
				railTurn.Advance(deltaTime);
				const XMVECTOR rotation = railTurn.Apply(target);
				const XMVECTOR position = result.r[3];
				result = XMMatrixRotationQuaternion(rotation);
				result.r[3] = position;
				const XMVECTOR viewHeading = rowMajorRot.r[2] * cosf(yaw) - rowMajorRot.r[0] * sinf(yaw);
				skeletonYaw = atan2f(-XMVectorGetX(XMVector3Dot(viewHeading, result.r[0])),
					XMVectorGetX(XMVector3Dot(viewHeading, result.r[2])));
			}
			airAngularVelocity = XMVectorZero();
			if (turningInAir && deltaTime > 0.0f)
			{
				// Sample displayed poses so the rate also works between physics ticks.
				XMVECTOR delta = XMQuaternionMultiply(XMQuaternionRotationMatrix(result),
					XMQuaternionConjugate(XMQuaternionRotationMatrix(mesh.model)));
				if (XMVectorGetW(delta) < 0.0f) delta = -delta;
				const float length = XMVectorGetX(XMVector3Length(delta));
				if (length > 0.00001f)
					airAngularVelocity = delta * (2.0f * atan2f(length, XMVectorGetW(delta)) / (length * deltaTime));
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

	bool isLMBPressed()
	{
		return GetAsyncKeyState(VK_LBUTTON);
	}

	bool isRMBPressed()
	{
		return GetAsyncKeyState(VK_RBUTTON);
	}

	bool jumpKeyIsDown = false;
	bool jumpReleased = false;
	DWORD jumpKeyDownTime = 0;
	DWORD releasedJumpDownTime = 0;
	DWORD jumpKeyUpTime = 0;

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
	XMVECTOR railUp = { 0.0f, 1.0f, 0.0f, 0.0f };
	XMVECTOR landingUp = { 0.0f, 1.0f, 0.0f, 0.0f };
	int landingUpLine = -1;

	float startAirDistance = 0;
	int lineIndex = 0;
	float pointIndex = 0;
	int lastLineIndex = 1; //id for previous line
	XMVECTOR lastCrossingDirection = XMVectorZero();
	float crossingDistanceLeft = 0.0f;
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

	float yOffset = .5 * 1000.;

	float chargeTimer = 0.0f;
	bool isCharging = false;
	float jumpChargeProgress = 1;
	float lastJumpAmpPercent = 1;
	float jumpProgress = 1;

	float landingTimer = 0;
	float landingCoef = 0;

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
	static constexpr float RailParallelAlignment = 0.98f;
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
	// Keep the takeoff control frame even if attraction switches back
	// to the original rail halfway through a turn.
	bool turningInAir = false;
	bool railEndFlight = false;
	int railEndTargetLine = -1;
	XMVECTOR departureVelocity = XMVectorZero();
	XMVECTOR jumpAlongVelocity = XMVectorZero();
	XMVECTOR jumpUp = { 0.0f, 1.0f, 0.0f, 0.0f };

	bool firstRun = true;
	bool respawnInProgress = true;

	static XMVECTOR ProjectRailUp(XMVECTOR up, XMVECTOR tangent)
	{
		return up - tangent * XMVectorGetX(XMVector3Dot(up, tangent));
	}

	static XMVECTOR OrthogonalizeRailUp(XMVECTOR tangent, XMVECTOR preferredUp, XMVECTOR fallbackUp)
	{
		constexpr float minUpProjectionSq = 0.000001f;
		XMVECTOR perpendicular = ProjectRailUp(preferredUp, tangent);
		if (XMVectorGetX(XMVector3LengthSq(perpendicular)) < minUpProjectionSq)
			perpendicular = ProjectRailUp(fallbackUp, tangent);
		if (XMVectorGetX(XMVector3LengthSq(perpendicular)) < minUpProjectionSq)
		{
			const XMVECTOR worldUp = fabsf(XMVectorGetY(tangent)) < 0.99f
				? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
				: XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
			perpendicular = ProjectRailUp(worldUp, tangent);
		}
		return XMVectorSetW(XMVector3Normalize(perpendicular), 0.0f);
	}

	static XMVECTOR TransportRailUp(XMVECTOR fromTangent, XMVECTOR toTangent, XMVECTOR up)
	{
		const XMVECTOR axis = XMVector3Cross(fromTangent, toTangent);
		const float axisLengthSq = XMVectorGetX(XMVector3LengthSq(axis));
		const float dot = XMVectorGetX(XMVector3Dot(fromTangent, toTangent));
		if (dot > -0.9999f && axisLengthSq > RailGeometryEpsilonSq)
		{
			const float angle = atan2f(sqrtf(axisLengthSq), dot);
			up = XMVector3Rotate(up, XMQuaternionRotationNormal(XMVector3Normalize(axis), angle));
		}
		return OrthogonalizeRailUp(toTangent, up, XMVector3Cross(toTangent, XMVector3Cross(up, fromTangent)));
	}

	XMVECTOR CalculateLandingUp(XMVECTOR startPos, XMVECTOR endPos)
	{
		const XMVECTOR tangent = getSmoothTangent();
		const XMVECTOR approachUp = jumpSourceLine >= 0 ? jumpUp : upVector;
		const XMVECTOR retainedUp = OrthogonalizeRailUp(tangent, approachUp, lineTangent * sign(speedFactor));
		const XMVECTOR lineToFeet = ProjectRailUp(startPos - endPos, tangent);
		const float bodyCenterOffset = respawnInProgress ? 0.0f : yOffset / 1000.0f;
		const float settleDistance = max(bodyCenterOffset, 0.1f);
		// Retain the approach side while the attraction pulls the feet onto the rail.
		if (landingUpLine == lineIndex &&
			XMVectorGetX(XMVector3LengthSq(lineToFeet)) <= settleDistance * settleDistance)
			return OrthogonalizeRailUp(tangent, landingUp, retainedUp);

		XMVECTOR upReference = approachUp;
		if (landingUpLine == lineIndex && !respawnInProgress)
		{
			const XMVECTOR projectedUp = ProjectRailUp(approachUp, tangent);
			const float feetOffset = XMVectorGetX(XMVector3Dot(lineToFeet, projectedUp));
			const float bodyOffset = bodyCenterOffset * XMVectorGetX(XMVector3LengthSq(projectedUp));
			// Keep the approaching side as attraction pulls the feet across the body-center threshold.
			if (bodyOffset > RailGeometryEpsilon && fabsf(feetOffset) <= bodyOffset)
				upReference = landingUp;
		}
		landingUpLine = lineIndex;
		const XMVECTOR lineToBody = lineToFeet + upReference * bodyCenterOffset;
		return OrthogonalizeRailUp(tangent, lineToBody, retainedUp);
	}

	struct RailProjection
	{
		int segment = -1;
		float fraction = 0.0f;
		float distanceSq = 1e30f;
		XMVECTOR position = XMVectorZero();
	};

	static RailProjection NearestPointOnRail(const Object::starline& line, XMVECTOR origin)
	{
		RailProjection nearest;
		for (int j = 0; j + 1 < line.pointCount; ++j)
		{
			const XMVECTOR start = F2V(line.point[j]);
			const XMVECTOR span = F2V(line.point[j + 1]) - start;
			const float lengthSq = XMVectorGetX(XMVector3LengthSq(span));
			if (lengthSq < RailGeometryEpsilonSq) continue;
			const float t = clamp(XMVectorGetX(XMVector3Dot(origin - start, span)) / lengthSq, 0.0f, 1.0f);
			const XMVECTOR point = start + span * t;
			const float distanceSq = XMVectorGetX(XMVector3LengthSq(point - origin));
			if (distanceSq < nearest.distanceSq)
				nearest = { j, t, distanceSq, point };
		}
		return nearest;
	}

	struct RailTargetScore
	{
		float missDistanceSq;
		float alignment;
		float forwardDistance;
		bool continuesJump = false;

		bool IsBetterThan(const RailTargetScore& other) const
		{
			if (continuesJump != other.continuesJump) return continuesJump;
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

	void ResetRailStep()
	{
		railStepTimeLeft = 0.0f;
		crossingDistanceLeft = 0.0f;
		lastCrossingDirection = XMVectorZero();
	}

	void BeginRailEndFlight(XMVECTOR tangent)
	{
		ResetRailStep();
		railEndFlight = true;
		railEndTargetLine = -1;
		landingUpLine = -1;
		railEndFlightTime = 0.0f;
		railEndStepConsumed = 0.0f;
		railEndBraking = false;
		// Keep the takeoff rail until contact if a jump crossed the endpoint.
		jumpAlongVelocity = XMVectorZero();
		departureVelocity = tangent * speed;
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
		// A jump follows the takeoff direction, even when the rail curls below it.
		if (Object::starLineList.line[jumpSourceLine].HasBendAt(speed > 0.0f))
			tangent = jumpAlongVelocity / speed;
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
		// Generated segments are consecutive. Prefer the matching side of the gap
		// only if it passes the usual capture tests for a jump.
		const bool forwardJump = speed > 0.0f;
		int continuation = -1;
		if (jumpSourceLine >= 0 && jumpSourceLine < Object::starLineList.lineCount &&
			Object::starLineList.line[jumpSourceLine].HasBendAt(forwardJump))
			continuation = jumpSourceLine + (forwardJump ? 1 : -1);

		for (int i = 0; i < Object::starLineList.lineCount; ++i)
		{
			const auto& line = Object::starLineList.line[i];
			// A tight curl can launch parallel to the rail we just left.
			if (i == lastLineIndex && line.HasBendAt(speed > 0.0f)) continue;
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
				RailTargetScore score = { missSq, alignmentAbs, forward, i == continuation && line.HasBendAt(!forwardJump) };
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

	void CompleteRailEndLanding(XMVECTOR position)
	{
		const XMVECTOR tangent = getSmoothTangent();
		// Carry the local up across gaps. Only a jump selects a landing side.
		railUp = jumpSourceLine >= 0 ? landingUp : OrthogonalizeRailUp(tangent, upVector, -lineTangent * sign(speedFactor));
		lineTangent = tangent;
		pos = position;
		speed = GetRailLandingSpeed(departureVelocity, lineTangent);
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
		if (jumpSourceLine >= 0) landingUp = CalculateLandingUp(pos, posOnLine);
		float distance = sqrtf(landing.distanceSq);
		startAirDistance = max(startAirDistance, max(distance, 0.001f));
		gravity.progress += railAttractionSpeed * deltaTime / max(distance, RailGeometryEpsilon);
		if (landing.touching) gravity.progress = 1.0f;
		float progress = clamp(gravity.progress, 0.0f, 1.0f);
		gravity.acceleratedT = progress * progress;
		if (gravity.acceleratedT > 0.99f)
			CompleteRailEndLanding(landing.position);
		else
			pos = XMVectorLerp(pos, landing.position, gravity.acceleratedT);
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
		if (jumpSourceLine >= 0) landingUp = CalculateLandingUp(pos, posOnLine);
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

		RailProjection closest, retained;
		int closestLine = -1;
		for (int i = 0; i < Object::starLineList.lineCount; ++i)
		{
			const RailProjection candidate = NearestPointOnRail(Object::starLineList.line[i], pos);
			if (i == landingUpLine) retained = candidate;
			if (candidate.distanceSq < closest.distanceSq)
			{
				closest = candidate;
				closestLine = i;
			}
		}

		// Track the foothold along the selected rail, even when two distances
		// fluctuate around equality. A distinctly closer rail can still take over.
		if (closestLine != landingUpLine && landingUpLine >= 0)
		{
			const float margin = GetRailContactRadius() * 0.5f;
			if (retained.segment >= 0 && sqrtf(retained.distanceSq) <= sqrtf(closest.distanceSq) + margin)
			{
				closest = retained;
				closestLine = landingUpLine;
			}
			else
			{
				gravity.progress = 0.0f;
				gravity.acceleratedT = 0.0f;
				landingUpLine = -1;
			}
		}
		if (closestLine < 0) return;

		lineIndex = closestLine;
		pointIndex = (float)closest.segment + closest.fraction;
		posOnLine = XMVectorSetW(closest.position, 0.0f);
		landingUp = CalculateLandingUp(pos, posOnLine);

		// Advance the landing progress based on the remaining distance.
		gravity.progress += gravity.speed * deltaTime / max(sqrtf(closest.distanceSq), RailGeometryEpsilon);
		// Clamp progress to the range [0, 1].
		const float progress = clamp(gravity.progress, 0.0f, 1.0f);
		// Square the progress to accelerate toward the rail.
		gravity.acceleratedT = progress * progress;
		pos = XMVectorLerp(pos, posOnLine, gravity.acceleratedT);
		if (gravity.acceleratedT > 0.99f)
		{
			lineTangent = getSmoothTangent();
			railUp = landingUp;
			speed = GetRailLandingSpeed(jumpAlongVelocity, lineTangent);
			jumpAlongVelocity = XMVectorZero();
			gravity.acceleratedT = 1.0f;
			gravity.mode = false;
			gravity.progress = 0.0f;
			pos = posOnLine;
			jump = false;
			jumpHeight = 0.0f;
			jumpSourceLine = -1;
			respawnInProgress = false;
			axisAngle = 0.0f;
			axisAngleSpeed = 0.0f;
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
			turningInAir = false;
			landingUpLine = -1;
			railEndFlight = false;
			railEndTargetLine = -1;
			departureVelocity = XMVectorZero();
			jumpAlongVelocity = XMVectorZero();
			railEndFlightTime = 0.0f;
			railEndStepConsumed = 0.0f;
			railEndBraking = false;
			railEndBrakeTime = 0.0f;
			railEndBrakeSpeed = 0.0f;
			jumpSourceLine = -1;
			speed = 0.0f;
			jump = false;
			jumpHeight = 0.0f;
			isCharging = false;
			inputController.jumpKeyIsDown = false;
			inputController.jumpReleased = false;
			chargeTimer = 0.0f;
			jumpChargeProgress = 1.0f;
			axisAngleSpeed = 0.0f;
			gravity.acceleratedT = 0.0f;

			ResetRailStep();
			cameraFirstFrame = true;
			inputController.mouse.railTurn = {};
			inputController.mouse.airAngularVelocity = XMVectorZero();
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

	void ProcessJump(float deltaTime, DWORD stepTime)
	{
		// Both messages can arrive between ticks. Consume the release once, on its tick.
		DWORD& downTime = inputController.jumpReleased
			? inputController.releasedJumpDownTime : inputController.jumpKeyDownTime;
		const bool released = inputController.jumpReleased && (LONG)(stepTime - inputController.jumpKeyUpTime) >= 0;
		const bool held = (inputController.jumpKeyIsDown || inputController.jumpReleased) &&
			(LONG)(stepTime - downTime) >= 0;
		if (released) inputController.jumpReleased = false;
		if (gravity.mode && held && !released) downTime = stepTime;
		if (railEndFlight) return;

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
			if (held && !released)
			{
				// Первый кадр нажатия кнопки
				isCharging = true;

				// Measure the charge from the key-down event timestamp.
				// Вычисляем точное физическое время удержания в миллисекундах
				chargeTimer = (float)(stepTime - downTime);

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
			else if (released)
			{
				isCharging = false;

				// Вычисляем чистую разницу времени между кликами в миллисекундах
				const float exactHoldDuration = (float)max((LONG)(inputController.jumpKeyUpTime - downTime), 0L);

				float progress = exactHoldDuration / MAX_CHARGE_TIME;
				if (progress > 1.0f) progress = 1.0f;
				lastJumpAmpPercent = progress;
				jumpChargeProgress = 1.0f - sqrtf(progress);

				// Ваша оригинальная S-образная кривая
				float smoothProgress = progress * progress * (3.0f - 2.0f * progress);
				jumpProgress = smoothProgress;
				//float smoothProgress = progress * progress * progress;

				jumpHeight = MIN_JUMP_IMPULSE + (MAX_JUMP_IMPULSE - MIN_JUMP_IMPULSE) * smoothProgress;

				ResetRailStep();
				jump = true;
				jumpSourceLine = lineIndex;
				landingUpLine = -1;
				railEndBraking = false;
				gravity.mode = true;
				gravity.progress = 0.0f;

				speed *= airSpeedAmp;
				// The airborne model can turn toward a rail without redirecting flight momentum.
				jumpAlongVelocity = lineTangent * speed;
				jumpUp = upVector;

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
			// Turning towards the landing rail must not steer the takeoff impulse.
			const XMVECTOR jumpRight = XMVector3Cross(jumpUp, lineTangent);
			XMVECTOR velocity = jumpHeight * jumpUp + jumpAlongVelocity + jumpRight * axisAngleSpeed;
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

	bool UpdateForwardInput(XMVECTOR worldLook)
	{
		const float alongRail = XMVectorGetX(XMVector3Dot(worldLook, lineTangent));
		if (fabsf(alongRail) <= 0.05f) return false;
		speedFactor = alongRail;
		return true;
	}

	void RemapForwardInput(XMVECTOR look, XMVECTOR oldForward, XMVECTOR oldUp, int moveInput)
	{
		// Looking across a parallel gap gives no forward/backward sign.
		if (UpdateForwardInput(look) || UpdateForwardInput(oldForward)) return;

		// At a perpendicular endpoint the only way out is into the rail.
		const int lastPoint = Object::starLineList.line[lineIndex].pointCount - 1;
		const float inputSign = moveInput < 0 ? -1.0f : 1.0f;
		if (pointIndex <= RailGeometryEpsilon) speedFactor = inputSign;
		else if (pointIndex >= lastPoint - RailGeometryEpsilon) speedFactor = -inputSign;
		else
		{
			// Break an exact tie to the right in the incoming frame, independent of vertex order.
			float along = XMVectorGetX(XMVector3Dot(look, lineTangent));
			if (fabsf(along) < RailForwardTolerance) along = XMVectorGetX(XMVector3Dot(oldForward, lineTangent));
			if (fabsf(along) < RailForwardTolerance) along = XMVectorGetX(XMVector3Dot(XMVector3Cross(oldUp, oldForward), lineTangent));
			if (fabsf(along) < RailForwardTolerance) along = XMVectorGetX(XMVector3Dot(oldUp, lineTangent));
			speedFactor = sign(along);
		}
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
		speed = clamp(speed, -maxSpeed, maxSpeed);
		float absSpeed = fabsf(speed);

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
			mesh.playStates[13].speed = animSpeed * 1.5f;
			mesh.playStates[3].speed = animSpeed * 0.5f;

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
		bool pressingRotation = false;
		if (inputController.isLeftPressed())
		{
			axisAngleSpeed -= axisAngleAccel * sign(speedFactor) * deltaTime;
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
		axisAngle += axisAngleSpeed * deltaTime;
	}

	XMVECTOR getSmoothTangent() const
	{
		const auto& currentLine = Object::starLineList.line[lineIndex];
		const int last = currentLine.pointCount - 1;
		const int current = clamp((int)floorf(pointIndex), 0, last - 1);
		const auto segmentDirection = [&](int index, int step) {
			for (; index >= 0 && index < last; index += step)
			{
				const XMVECTOR span = XMVectorSetW(F2V(currentLine.point[index + 1]) - F2V(currentLine.point[index]), 0.0f);
				if (XMVectorGetX(XMVector3LengthSq(span)) >= RailGeometryEpsilonSq)
					return XMVector3Normalize(span);
			}
			return XMVectorZero();
			};

		// Blend the two vertex tangents symmetrically, even when points repeat.
		const XMVECTOR before = segmentDirection(current - 1, -1);
		const XMVECTOR after = segmentDirection(current + 1, 1);
		const XMVECTOR span = XMVectorSetW(F2V(currentLine.point[current + 1]) - F2V(currentLine.point[current]), 0.0f);
		if (XMVectorGetX(XMVector3LengthSq(span)) < RailGeometryEpsilonSq)
		{
			const XMVECTOR sum = before + after;
			return XMVectorGetX(XMVector3LengthSq(sum)) < RailGeometryEpsilonSq ? lineTangent : XMVector3Normalize(sum);
		}

		const XMVECTOR tangent = XMVector3Normalize(span);
		const auto vertexTangent = [&](XMVECTOR neighbor) {
			// Keep the segment's direction through a sharp reversal.
			if (XMVectorGetX(XMVector3Dot(tangent, neighbor)) < -0.9999f) return tangent;
			return XMVector3Normalize(tangent + neighbor);
			};
		const float fraction = clamp(pointIndex - (float)current, 0.0f, 1.0f);
		return XMVector3Normalize(XMVectorLerp(vertexTangent(before), vertexTangent(after), fraction));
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

		XMVECTOR airTangent = getSmoothTangent();
		// Keep the incoming frame's direction as the hero approaches a reversed rail.
		if (!respawnInProgress && lineIndex != lastLineIndex)
		{
			turningInAir = true;
			float alignment = XMVectorGetX(XMVector3Dot(airTangent, forwardVector));
			if (fabsf(alignment) < RailForwardTolerance)
				alignment = XMVectorGetX(XMVector3Dot(airTangent, rightVector));
			if (fabsf(alignment) < RailForwardTolerance)
				alignment = XMVectorGetX(XMVector3Dot(airTangent, upVector));
			if (alignment < 0.0f) airTangent = -airTangent;
		}

		// 3. Вычисляем ТЕКУЩУЮ физическую дистанцию до нити приземления
		const float distanceToLine = XMVectorGetX(XMVector3Length(pos - posOnLine));
		const XMVECTOR airUp = OrthogonalizeRailUp(airTangent, landingUp, upVector);
		// 5. Строим честный правый вектор целевого базиса
		const XMVECTOR airRight = XMVector3Normalize(XMVector3Cross(airUp, airTangent));
		// 6. Собираем ЦЕЛЕВУЮ Row-Major матрицу, к которой персонаж должен быть развернут
		const XMMATRIX targetAirMatrix = getHeroOnRailsMatrix(airTangent, airUp, airRight);
		XMVECTOR targetQuat = XMQuaternionRotationMatrix(targetAirMatrix);

		const XMVECTOR currentQuat = XMQuaternionRotationMatrix(getHeroOnRailsMatrix(forwardVector, upVector, rightVector));
		airProgress = powf(clamp(1.0f - distanceToLine / max(startAirDistance, 0.001f), 0.0f, 1.0f), 2.5f);
		const float blendStep = powf(gravity.acceleratedT, 0.85f);

		// Attraction accelerates in the last few ticks. Limit only the airborne
		// turn, leaving the impulse and steering unchanged. The mesh finishes
		// any remaining rotation from its last displayed pose on contact.
		float turnStep = blendStep;
		if (turningInAir)
		{
			const float dot = fabsf(XMVectorGetX(XMQuaternionDot(currentQuat, targetQuat)));
			const float angle = 2.0f * acosf(min(dot, 1.0f));
			const float maxTurn = DegreesToRadians(300.0f) * deltaTime;
			if (angle > maxTurn) turnStep = min(turnStep, maxTurn / angle);
		}
		const XMVECTOR smoothQuat = XMQuaternionSlerp(currentQuat, targetQuat, turnStep);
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

	struct NearbyRailEnd
	{
		XMVECTOR position = XMVectorZero();
		XMVECTOR incoming = XMVectorZero();
		float distanceSq = -1.0f;

		int SharedEndpoint(const Object::starline& line) const
		{
			if (line.pointCount < 2 || distanceSq < 0.0f) return -1;
			constexpr float coincidenceSq = 0.001f * 0.001f;
			for (int endpoint : { 0, line.pointCount - 1 })
			{
				if (XMVectorGetX(XMVector3LengthSq(F2V(line.point[endpoint]) - position)) <= coincidenceSq)
					return endpoint;
			}
			return -1;
		}
	};

	NearbyRailEnd GetNearbyRailEnd(XMVECTOR origin)
	{
		const auto& source = Object::starLineList.line[lineIndex];
		const float toStart = XMVectorGetX(XMVector3LengthSq(origin - F2V(source.point[0])));
		const float toEnd = XMVectorGetX(XMVector3LengthSq(origin - F2V(source.point[source.pointCount - 1])));
		NearbyRailEnd node;
		const float range = RailStepDistance + GetRailContactRadius();
		if (min(toStart, toEnd) <= range * range &&
			GetRailEnd(lineIndex, toEnd < toStart, node.position, node.incoming))
		{
			node.distanceSq = min(toStart, toEnd);
			if (toStart <= toEnd) node.incoming = -node.incoming;
		}
		return node;
	}

	// Choose the nearest foothold on each rail using the actual smoothed 3D geometry.
	bool FindStepToNearbyRail(XMVECTOR origin, XMVECTOR look, XMVECTOR sourceTangent, int current, const NearbyRailEnd& node,
		int& targetLine, float& targetPoint, XMVECTOR& targetPosition, float& targetSign) const
	{
		const float aimThreshold = 0.8f;
		const auto& source = Object::starLineList.line[lineIndex];
		const float alongSource = XMVectorGetX(XMVector3Dot(look, sourceTangent));
		const bool forward = alongSource >= 0.0f;
		const int endIndex = forward ? source.pointCount - 1 : 0;
		const XMVECTOR sourceEnd = F2V(source.point[endIndex]);
		const float contact = GetRailContactRadius();
		const bool leavingEnd = !source.HasBendAt(forward) && fabsf(alongSource) >= aimThreshold &&
			current == (forward ? endIndex - 1 : 0) &&
			XMVectorGetX(XMVector3LengthSq(sourceEnd - origin)) <= contact * contact;
		if (!leavingEnd && fabsf(alongSource) >= 0.99f) return false;

		float bestAlignment = -1.0f;
		float bestDistanceSq = RailStepDistance * RailStepDistance;
		for (int i = 0; i < Object::starLineList.lineCount; ++i)
		{
			if (i == lineIndex) continue;
			const auto& line = Object::starLineList.line[i];
			if (line.aabbValid &&
				(XMVectorGetX(origin) < line.aabbMin.x - RailStepDistance || XMVectorGetX(origin) > line.aabbMax.x + RailStepDistance ||
					XMVectorGetY(origin) < line.aabbMin.y - RailStepDistance || XMVectorGetY(origin) > line.aabbMax.y + RailStepDistance ||
					XMVectorGetZ(origin) < line.aabbMin.z - RailStepDistance || XMVectorGetZ(origin) > line.aabbMax.z + RailStepDistance))
				continue;

			// A branch of this junction must be entered through its common end.
			// A separate nearby rail can still be reached by a side step.
			if (node.SharedEndpoint(line) >= 0) continue;
			const RailProjection step = NearestPointOnRail(line, origin);
			if (step.segment < 0 || step.distanceSq > RailStepDistance * RailStepDistance) continue;

			const int nearest = step.segment;
			const float distanceSq = step.distanceSq;
			const float fraction = step.fraction;
			const XMVECTOR foothold = step.position;
			const XMVECTOR tangent = XMVector3Normalize(F2V(line.point[nearest + 1]) - F2V(line.point[nearest]));
			const XMVECTOR gap = foothold - origin;
			const float ahead = XMVectorGetX(XMVector3Dot(look, gap));
			const float across = distanceSq > RailGeometryEpsilonSq ? ahead / sqrtf(distanceSq) : 0.0f;
			const float along = XMVectorGetX(XMVector3Dot(look, tangent));
			const bool aimingAcross = across >= aimThreshold && (leavingEnd || across > fabsf(alongSource) + 0.015f);
			const bool continuation = leavingEnd && fabsf(along) >= aimThreshold &&
				XMVectorGetX(XMVector3Dot(foothold - sourceEnd, look)) >= -contact;
			if (!aimingAcross && !continuation) continue;

			float direction = along;
			const float parallel = XMVectorGetX(XMVector3Dot(sourceTangent, tangent));
			if (fabsf(parallel) < RailParallelAlignment)
			{
				// The nearest point on a diagonal can be on the wrong side of a crossing.
				// Predict the meeting point, then verify both rails actually reach it.
				const XMVECTOR acrossRail = sourceTangent - tangent * parallel;
				const float offset = XMVectorGetX(XMVector3Dot(gap, acrossRail)) / (1.0f - parallel * parallel);
				const XMVECTOR meeting = origin + sourceTangent * offset;
				if (NearestPointOnRail(line, meeting).distanceSq <= contact * contact &&
					NearestPointOnRail(source, meeting).distanceSq <= contact * contact) continue;
			}
			if (fabsf(direction) < 0.2f || (aimingAcross && fabsf(parallel) >= RailParallelAlignment && fabsf(speed) > 0.001f))
			{
				const float sourceSign = fabsf(speed) > 0.001f ? sign(speed) : sign(alongSource);
				direction = sourceSign * parallel;
			}
			const bool atStart = nearest == 0 && fraction <= RailGeometryEpsilon;
			const bool atEnd = nearest + 2 == line.pointCount && fraction >= 1.0f - RailGeometryEpsilon;
			if ((atStart && direction < 0.0f) || (atEnd && direction > 0.0f))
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

	// Keep the full 3D direction for ranking. For a pitched camera, also
	// accept a matching bearing on the hero's local plane (including banks).
	bool AimingAlongRail(XMVECTOR look, XMVECTOR exitDirection, float alignment) const
	{
		constexpr float minAlignment = 0.70710678f - RailGeometryEpsilon; // cos(45 degrees), inclusive
		if (alignment >= minAlignment) return true;
		if (alignment <= 0.0f) return false;

		const float pitch = XMVectorGetX(XMVector3Dot(look, upVector));
		const float slope = XMVectorGetX(XMVector3Dot(exitDirection, upVector));
		const float along = alignment - pitch * slope;
		const float lengthProductSq = (1.0f - pitch * pitch) * (1.0f - slope * slope);
		return lengthProductSq > 0.1f && along > 0.0f &&
			along * along >= minAlignment * minAlignment * lengthProductSq;
	}

	bool TrySwitchAtCrossing(XMVECTOR travelLook, float deltaTime, RailCorner* corner = nullptr)
	{
		if (lineIndex < 0 || lineIndex >= Object::starLineList.lineCount) return false;
		const auto& source = Object::starLineList.line[lineIndex];
		if (source.pointCount < 2) return false;

		if (gravity.mode || jump || isCharging) return false;
		const float junctionRadius = 2.0f;
		const float contactRadius = GetRailContactRadius();
		const float reach = min(junctionRadius, contactRadius + fabsf(speed) * deltaTime);
		const float reachSq = reach * reach;
		// Look farther only to anticipate the visible bend. A distant exit
		// must never compete with a reachable one or start a transfer.
		const float travelSpeed = fabsf(speed);
		const float extent = corner && travelSpeed > 0.2f ? min(contactRadius * 2.0f, travelSpeed * 0.12f) : 0.0f;
		const float scan = max(reach, extent);
		const float scanSq = scan * scan;

		const int current = clamp((int)floorf(pointIndex), 0, source.pointCount - 2);
		const XMVECTOR origin = XMVectorLerp(F2V(source.point[current]), F2V(source.point[current + 1]),
			clamp(pointIndex - (float)current, 0.0f, 1.0f));
		if (XMVectorGetX(XMVector3LengthSq(travelLook)) < RailGeometryEpsilonSq)
		{
			lastCrossingDirection = XMVectorZero();
			return false;
		}
		if (railStepTimeLeft > 0.0f || crossingDistanceLeft > 0.0f) return false;
		const XMVECTOR lookDirection = XMVector3Normalize(travelLook);
		// One choice per junction until the player releases movement, deliberately
		// turns the view, or moves away from the node.
		if (XMVectorGetX(XMVector3LengthSq(origin - lastCrossingPosition)) > junctionRadius * junctionRadius)
			lastCrossingDirection = XMVectorZero();
		constexpr float sameDirection = 0.9063f; // cos(25 degrees)
		if (XMVectorGetX(XMVector3Dot(lookDirection, lastCrossingDirection)) > sameDirection) return false;

		const XMVECTOR sourceTangent = getSmoothTangent();
		const float currentAlignment = fabsf(XMVectorGetX(XMVector3Dot(sourceTangent, lookDirection)));

		int first = current;
		int last = current;
		while (first > 0 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[first]) - origin)) < reachSq)
			--first;
		while (last < source.pointCount - 2 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[last + 1]) - origin)) < reachSq)
			++last;

		int scanFirst = first, scanLast = last;
		while (scanFirst > 0 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[scanFirst]) - origin)) < scanSq)
			--scanFirst;
		while (scanLast < source.pointCount - 2 && XMVectorGetX(XMVector3LengthSq(F2V(source.point[scanLast + 1]) - origin)) < scanSq)
			++scanLast;

		constexpr float positionTolerance = 0.001f;
		struct Exit
		{
			float alignment = -1.0f;
			float distanceSq = 0.0f;
			float straightness = 1.0f;
			bool intersects = false;
			float direction = 1.0f;
			int line = -1;
			float point = 0.0f;
			XMVECTOR position = XMVectorZero();
			XMVECTOR outward = XMVectorZero();
		} selected, preview;

		const NearbyRailEnd node = GetNearbyRailEnd(origin);
		const bool nearEnd = node.distanceSq >= 0.0f && node.distanceSq <= reachSq;
		const bool nearCrossing = nearEnd || currentAlignment < 1.0f - RailGeometryEpsilon;
		const int crossingLineCount = nearCrossing || (node.distanceSq >= 0.0f && node.distanceSq <= scanSq)
			? Object::starLineList.lineCount : 0;
		for (int i = 0; i < crossingLineCount; ++i)
		{
			if (i == lineIndex) continue;
			const auto& line = Object::starLineList.line[i];
			if (line.aabbValid &&
				(XMVectorGetX(origin) < line.aabbMin.x - scan || XMVectorGetX(origin) > line.aabbMax.x + scan ||
					XMVectorGetY(origin) < line.aabbMin.y - scan || XMVectorGetY(origin) > line.aabbMax.y + scan ||
					XMVectorGetZ(origin) < line.aabbMin.z - scan || XMVectorGetZ(origin) > line.aabbMax.z + scan))
				continue;

			const int endpoint = node.SharedEndpoint(line);
			if (endpoint >= 0)
			{
				// Compare actual exits, including the path back along the incoming line.
				// The incoming line has no forward continuation beyond the node.
				if (node.distanceSq > scanSq) continue;
				Exit& best = nearEnd ? selected : preview;
				XMVECTOR point, tangent;
				if (!GetRailEnd(i, endpoint != 0, point, tangent)) continue;
				const float direction = endpoint == 0 ? 1.0f : -1.0f;
				const XMVECTOR outward = tangent * direction;
				const float alignment = XMVectorGetX(XMVector3Dot(lookDirection, outward));
				const float back = -XMVectorGetX(XMVector3Dot(lookDirection, node.incoming));
				if (alignment <= back + RailTargetScoreTolerance || alignment < best.alignment - RailGeometryEpsilon ||
					!AimingAlongRail(lookDirection, outward, alignment)) continue;
				// Rank every exit by angle. Only an exact tie favors the turn over going straight.
				const float straightness = fabsf(XMVectorGetX(XMVector3Dot(outward, node.incoming)));
				if (fabsf(alignment - best.alignment) <= RailGeometryEpsilon && straightness >= best.straightness) continue;
				best.straightness = straightness;
				best.alignment = alignment;
				best.distanceSq = node.distanceSq;
				best.line = i;
				best.point = (float)endpoint;
				best.position = point;
				best.direction = direction;
				best.outward = outward;
				best.intersects = true;
				continue;
			}

			for (int j = 0; j + 1 < line.pointCount; ++j)
			{
				const XMVECTOR start = F2V(line.point[j]);
				const XMVECTOR segment = F2V(line.point[j + 1]) - start;
				const float lengthSq = XMVectorGetX(XMVector3LengthSq(segment));
				if (lengthSq < RailGeometryEpsilonSq) continue;
				const float nearFraction = clamp(XMVectorGetX(XMVector3Dot(origin - start, segment)) / lengthSq, 0.0f, 1.0f);
				if (XMVectorGetX(XMVector3LengthSq(start + segment * nearFraction - origin)) > scanSq) continue;
				const XMVECTOR tangent = segment / sqrtf(lengthSq);
				const float lookAlong = XMVectorGetX(XMVector3Dot(lookDirection, tangent));
				const float alignment = fabsf(lookAlong);
				if (!nearCrossing || alignment < currentAlignment - RailGeometryEpsilon ||
					!AimingAlongRail(lookDirection, tangent * sign(lookAlong), alignment)) continue;

				for (int k = scanFirst; k <= scanLast; ++k)
				{
					const XMVECTOR sourceStart = F2V(source.point[k]);
					const XMVECTOR sourceSpan = F2V(source.point[k + 1]) - sourceStart;
					const float sourceLengthSq = XMVectorGetX(XMVector3LengthSq(sourceSpan));
					if (sourceLengthSq < RailGeometryEpsilonSq) continue;
					const float sourceAlignment = fabsf(XMVectorGetX(XMVector3Dot(sourceSpan, tangent)));
					if (sourceAlignment >= RailParallelAlignment * sqrtf(sourceLengthSq)) continue;

					const float sourceTime = FindClosestRailApproachTime(
						sourceSpan, sourceLengthSq, segment, lengthSq, sourceStart - start);
					const XMVECTOR sourcePoint = sourceStart + sourceSpan * sourceTime;
					const float fraction = clamp(XMVectorGetX(XMVector3Dot(sourcePoint - start, segment)) / lengthSq, 0.0f, 1.0f);
					const XMVECTOR projected = start + segment * fraction;
					const float separationSq = XMVectorGetX(XMVector3LengthSq(projected - sourcePoint));
					const float distanceSq = XMVectorGetX(XMVector3LengthSq(projected - origin));
					const float sourceDistanceSq = XMVectorGetX(XMVector3LengthSq(sourcePoint - origin));
					if (separationSq > contactRadius * contactRadius || distanceSq > scanSq || sourceDistanceSq > scanSq) continue;

					if ((j == 0 && fraction <= RailGeometryEpsilon && lookAlong < 0.0f) ||
						(j + 2 == line.pointCount && fraction >= 1.0f - RailGeometryEpsilon && lookAlong > 0.0f)) continue;
					const float ahead = XMVectorGetX(XMVector3Dot(sourcePoint - origin, sourceTangent)) * sign(speed);
					if (ahead < -contactRadius) continue;

					const bool reachable = k >= first && k <= last && distanceSq <= reachSq && sourceDistanceSq <= reachSq;
					Exit& best = reachable ? selected : preview;
					const float scoreDistanceSq = distanceSq + separationSq;
					if (alignment < best.alignment - RailGeometryEpsilon ||
						(fabsf(alignment - best.alignment) <= RailGeometryEpsilon && scoreDistanceSq >= best.distanceSq)) continue;
					best.straightness = fabsf(XMVectorGetX(XMVector3Dot(tangent, sourceTangent)));
					best.alignment = alignment;
					best.distanceSq = scoreDistanceSq;
					best.direction = sign(lookAlong);
					best.line = i;
					best.point = (float)j + fraction;
					best.position = projected;
					best.outward = tangent * best.direction;
					best.intersects = separationSq <= positionTolerance * positionTolerance;
				}
			}
		}

		const bool sideStep = selected.line < 0;
		const bool stepping = sideStep && FindStepToNearbyRail(origin, lookDirection, sourceTangent, current, node,
			selected.line, selected.point, selected.position, selected.direction);
		const XMVECTOR approach = sourceTangent * sign(speed);
		const Exit& exit = sideStep ? preview : selected;
		// Check coincidence at the junction itself. A curved approach need
		// not be perfectly aligned with the final segment yet.
		if (corner && !stepping && extent > 0.0f && exit.intersects)
		{
			const float ahead = XMVectorGetX(XMVector3Dot(exit.position - origin, approach));
			const XMVECTOR exitUp = OrthogonalizeRailUp(exit.outward, upVector,
				-approach * XMVectorGetX(XMVector3Dot(upVector, exit.outward)));
			corner->Aim(approach, exit.outward, exitUp, ahead, extent, travelSpeed);
		}
		if (selected.line < 0) return false;

		const XMVECTOR offset = origin - selected.position;
		const float distance = XMVectorGetX(XMVector3Length(offset));
		// Keep the incoming frame and jump momentum until this step reaches
		// the turn. Only a gap or a turn from rest needs a longer transfer.
		const float ahead = -XMVectorGetX(XMVector3Dot(offset, approach));
		if (!sideStep && fabsf(speed) > 0.2f && ahead > fabsf(speed) * deltaTime + positionTolerance)
			return false;
		railStepOffset = offset;
		if (distance > RailGeometryEpsilon)
		{
			if (sideStep)
				railStepTimeLeft = RailStepDuration;
			else
			{
				crossingDistanceLeft = distance;
				railStepOffset /= distance;
			}
		}
		lastCrossingDirection = lookDirection;
		lastCrossingPosition = selected.position;
		lineIndex = selected.line;
		pointIndex = selected.point;
		posOnLine = selected.position;
		pos = origin;
		lineTangent = getSmoothTangent();
		const XMVECTOR incoming = sourceTangent * sign(fabsf(speed) > 0.001f ? speed : speedFactor);
		const XMVECTOR outgoing = lineTangent * selected.direction;
		speed = fabsf(speed) * selected.direction;
		railUp = OrthogonalizeRailUp(lineTangent, upVector, -incoming * XMVectorGetX(XMVector3Dot(upVector, outgoing)));

		axisAngle = 0.0f;
		axisAngleSpeed = 0.0f;
		railEndBraking = false;
		return true;
	}

	void UpdateHeroOnLine(float deltaTime)
	{
		if (lineIndex < 0 || lineIndex >= Object::starLineList.lineCount) return;

		turningInAir = false;
		lastLineIndex = lineIndex; //take last line index

		const auto& currentLine = Object::starLineList.line[lineIndex];
		if (currentLine.pointCount < 2) return;

		int maxPointIdx = currentLine.pointCount - 1;
		pointIndex = clamp(pointIndex, 0.0f, (float)maxPointIdx);

		const bool movingForward = speed > 0.0f;
		float remainingDistance = fabsf(speed) * deltaTime;
		// Spend the movement budget reaching the junction before advancing
		// on the chosen rail. A slow or stationary player can still step over.
		if (crossingDistanceLeft > 0.0f)
		{
			const float step = max(remainingDistance, GetRailContactRadius() * deltaTime / RailStepDuration);
			const float approach = min(crossingDistanceLeft, step);
			crossingDistanceLeft -= approach;
			remainingDistance = max(0.0f, remainingDistance - approach);
		}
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

		railUp = TransportRailUp(lineTangent, tangentSmooth, railUp);
		lineTangent = tangentSmooth;
		// ====================================================================
		// УПРАВЛЕНИЕ ТВИСТОМ ВОКРУГ СГЛАЖЕННОГО ТАНГЕНСА
		// ====================================================================
		const XMVECTOR twist = XMQuaternionRotationNormal(lineTangent, -axisAngle);
		upVector = XMVector3Rotate(railUp, twist);
		rightVector = XMVector3Normalize(XMVector3Cross(upVector, lineTangent));
		forwardVector = lineTangent;
		pos = posOnLine;
		if (crossingDistanceLeft > 0.0f)
			pos += railStepOffset * crossingDistanceLeft;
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
			if (!gravity.mode)
			{
				// The residual step reached a new rail. Publish its basis at contact.
				UpdateHeroOnLine(0.0f);
				return;
			}
		}

		Object::heroOnRails = getHeroOnRailsMatrix(forwardVector, upVector, rightVector);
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
		{
		}

		arrow(float4 Position, float4 Direction, float Charge, XMMATRIX Rotation)
			: startPosition(Position), position(Position), direction(Direction), charge(Charge), rotation(Rotation)
		{
		}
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

	void DrawBow(float deltaTime, XMVECTOR renderPosition) {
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

			float4 position = V2F(renderPosition) + GetUpVectorFromMatrix(matrix) * 0.8f + GetLookVectorFromMatrix(matrix) * 0.9f;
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

	void DrawShield(float deltaTime, XMVECTOR renderPosition) {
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

			float4 position = V2F(renderPosition) + GetUpVectorFromMatrix(matrix) * 0.8f + GetLookVectorFromMatrix(matrix) * 0.9f;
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



struct HeroRenderPose
{
	XMVECTOR position;
	XMVECTOR rotation;
	float landingOffset;
	float speed;
	float attractionProgress;
	float jumpChargeProgress;

	static HeroRenderPose Capture(const hero_& hero)
	{
		XMMATRIX basis = XMMatrixIdentity();
		basis.r[0] = hero.rightVector;
		basis.r[1] = hero.upVector;
		basis.r[2] = hero.forwardVector;
		// Interpolate the offset, since the landing timer resets from 1 to 0 at takeoff.
		const float smoothLT = sqrtf(smoothstep(0, 1, hero.landingCoef));
		const float landingCamAmp = 0.2f;
		const float landingOffset = sinf(PI * smoothLT * 2) * (1 - smoothLT) * landingCamAmp * hero.lastJumpAmpPercent;
		return {
			hero.pos, XMQuaternionNormalize(XMQuaternionRotationMatrix(basis)),
			landingOffset, fabsf(hero.speed), hero.gravity.acceleratedT, hero.jumpChargeProgress
		};
	}

	static HeroRenderPose Interpolate(const HeroRenderPose& previous, const HeroRenderPose& current, float alpha)
	{
		return {
			XMVectorLerp(previous.position, current.position, alpha),
			XMQuaternionSlerp(previous.rotation, current.rotation, alpha),
			lerp(previous.landingOffset, current.landingOffset, alpha),
			lerp(previous.speed, current.speed, alpha),
			lerp(previous.attractionProgress, current.attractionProgress, alpha),
			lerp(previous.jumpChargeProgress, current.jumpChargeProgress, alpha)
		};
	}
};

struct gameCamera_ {

	float lensAngle = 100;
	float posInertion = 3;
	float rotInertion = 1;

	XMVECTOR smoothedHeroPos = XMVectorZero();
	XMVECTOR smoothedHeroRotQ = XMQuaternionIdentity();
	XMVECTOR previousHeroPos = XMVectorZero();
	XMVECTOR previousHeroRotQ = XMQuaternionIdentity();
	RailTurn horizon;
	float framingOffset = 0.0f;
	float airRoll = 0.0f;
	float airRollSpeed = 0.0f;

	// Глобальные координаты камеры
	XMVECTOR finalCameraEye = XMVectorSet(0.0f, 5.0f, -25.0f, 1.0f);
	XMVECTOR finalCameraAt = XMVectorZero();
	XMVECTOR finalCameraUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);

	XMVECTOR GetWorldLookDirection(XMVECTOR rotation) const
	{
		const float pitch = inputController.mouse.pitch;
		const float yaw = inputController.mouse.yaw;
		const XMVECTOR localLook = XMVectorSet(-cosf(pitch) * sinf(yaw), -sinf(pitch), cosf(pitch) * cosf(yaw), 0);
		return XMVector3Rotate(localLook, rotation);
	}

	XMVECTOR GetWorldLookDirection() const
	{
		return GetWorldLookDirection(smoothedHeroRotQ);
	}

	XMVECTOR ViewRotation(XMVECTOR railRotation) const
	{
		const auto& mouse = inputController.mouse;
		const XMVECTOR orbit = XMQuaternionRotationRollPitchYaw(mouse.pitch, -mouse.yaw, 0.0f);
		return XMQuaternionNormalize(XMQuaternionMultiply(orbit, railRotation));
	}

	XMVECTOR ApplyAirRoll(XMVECTOR view) const
	{
		if (airRoll == 0.0f) return view;
		return XMQuaternionMultiply(XMQuaternionRotationRollPitchYaw(0, 0, airRoll), view);
	}

	void FollowAirRoll(XMVECTOR view, XMVECTOR body, float dt)
	{
		// During a jump follow the visible bank only. Never steer the jump
		// with it. If the target is lost, ease back to the takeoff horizon.
		const bool approaching = hero.gravity.mode && hero.turningInAir;
		airRollSpeed = 0.0f;
		if (dt <= 0.0f || (!approaching && airRoll == 0.0f)) return;
		float delta = -airRoll;
		if (approaching)
		{
			const XMVECTOR bodyUp = XMMatrixRotationQuaternion(body).r[1];
			const XMMATRIX rail = XMMatrixRotationQuaternion(smoothedHeroRotQ);
			if (XMVectorGetX(XMVector3Dot(rail.r[1], hero.landingUp)) < -0.999f)
			{
				// For a full inversion, measure the bank around the takeoff rail.
				// Projecting it into a pitched view creates two speed peaks and
				// can even lose the up vector halfway through the turn.
				float bank = atan2f(-XMVectorGetX(XMVector3Dot(bodyUp, rail.r[0])),
					XMVectorGetX(XMVector3Dot(bodyUp, rail.r[1])));
				// Looking back reverses screen roll. Keep the chosen side of
				// the half-turn if the player pans across the rail in midair.
				if (fabsf(airRoll) > 0.0001f) bank = copysignf(bank, airRoll);
				else if (cosf(inputController.mouse.yaw) < 0.0f) bank = -bank;
				delta = bank - airRoll;
			}
			else
			{
				const XMMATRIX axes = XMMatrixRotationQuaternion(ApplyAirRoll(view));
				const float x = XMVectorGetX(XMVector3Dot(bodyUp, axes.r[0]));
				const float y = XMVectorGetX(XMVector3Dot(bodyUp, axes.r[1]));
				// A body aligned with the view direction has no screen-space up.
				if (x * x + y * y < 0.01f) return;
				delta = atan2f(-x, y);
			}
		}
		const float limit = DegreesToRadians(300.0f) * dt;
		const float rollStep = clamp(delta * (1.0f - ::std::exp(-20.0f * dt)), -limit, limit);
		airRoll += rollStep;
		airRollSpeed = rollStep / dt;
		if (!approaching && fabsf(airRoll) < 0.0001f) airRoll = 0.0f;
	}

	float FramingWeight() const
	{
		return powf(fabsf(cosf(inputController.mouse.pitch)), 5.0f);
	}

	void PreserveLookAfterCrossing(XMVECTOR cameraForward)
	{
		// Orbit angles are local to the rail. Express the same world view in the new frame.
		const XMMATRIX& basis = Object::heroOnRails;
		const XMVECTOR look = XMVector3Normalize(cameraForward);
		const float right = XMVectorGetX(XMVector3Dot(look, basis.r[0]));
		const float up = XMVectorGetX(XMVector3Dot(look, basis.r[1]));
		const float forward = XMVectorGetX(XMVector3Dot(look, basis.r[2]));
		const XMVECTOR oldView = ApplyAirRoll(horizon.Apply(ViewRotation(smoothedHeroRotQ)));
		airRoll = 0.0f;
		const float oldFraming = FramingWeight() + framingOffset * horizon.Weight();

		if (right * right + forward * forward < 0.000001f)
		{
			// Looking along the new up axis leaves yaw undefined. Retain the
			// visible right axis instead of letting roundoff select a half-turn.
			const XMVECTOR oldRight = XMMatrixRotationQuaternion(oldView).r[0];
			inputController.mouse.yaw = atan2f(XMVectorGetX(XMVector3Dot(oldRight, basis.r[2])),
				XMVectorGetX(XMVector3Dot(oldRight, basis.r[0])));
		}
		else
			inputController.mouse.yaw = atan2f(-right, forward);
		const float pitchLimit = DegreesToRadians(85);
		inputController.mouse.pitch = clamp(-asinf(clamp(up, -1.0f, 1.0f)), -pitchLimit, pitchLimit);
		smoothedHeroRotQ = XMQuaternionNormalize(XMQuaternionRotationMatrix(basis));

		// Controls use the new basis immediately. Ease only the visual horizon,
		// pitch-limit correction and framing, including an unfinished transfer.
		horizon.Begin(oldView, ViewRotation(smoothedHeroRotQ), 0.66f, XMVectorSet(0, 0, airRollSpeed, 0));
		airRollSpeed = 0.0f;
		framingOffset = oldFraming - FramingWeight();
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

	XMMATRIX calcCameraMatrix(XMVECTOR right, XMVECTOR up, XMVECTOR forward, XMVECTOR eye)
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

	void UpdateFollow(float deltaTime, const HeroRenderPose& pose)
	{
		previousHeroPos = smoothedHeroPos;
		previousHeroRotQ = smoothedHeroRotQ;

		// Сглаживание инерции (Защита от стартовых бросков)
		if (cameraFirstFrame || hero.respawnInProgress)
		{
			if (cameraFirstFrame)
			{
				previousHeroPos = pose.position;
				previousHeroRotQ = pose.rotation;
			}
			smoothedHeroPos = pose.position;
			smoothedHeroRotQ = pose.rotation;
			horizon = {};
			airRoll = airRollSpeed = 0.0f;
			framingOffset = 0.0f;
			cameraFirstFrame = false;
		}
		else
		{
			// Используем экспоненту для независимости от FPS
			float posStep = 1.0f - ::std::exp(-posInertion * deltaTime);
			float rotStep = 1.0f - ::std::exp(-rotInertion * deltaTime);

			smoothedHeroPos = XMVectorLerp(smoothedHeroPos, pose.position, posStep);
			if (!hero.gravity.mode || (!hero.turningInAir && hero.lineIndex == hero.lastLineIndex))
				smoothedHeroRotQ = XMQuaternionSlerp(smoothedHeroRotQ, pose.rotation, rotStep);
		}
	}

	XMMATRIX UpdateView(float deltaTime, const HeroRenderPose& pose, float alpha)
	{
		float camRadius = 2.f; // Distance from the camera to the hero.

		if (hero.respawnInProgress)
		{
			camRadius = lerp(1.5f, camRadius, pose.attractionProgress);
		}

		// Восстанавливаем сглаженную матрицу ориентации нити из кватерниона
		const XMVECTOR frameRotation = XMQuaternionSlerp(previousHeroRotQ, smoothedHeroRotQ, alpha);
		horizon.Advance(deltaTime);
		const XMVECTOR orbit = horizon.Apply(ViewRotation(frameRotation));
		FollowAirRoll(orbit, pose.rotation, clamp(deltaTime, 0.0f, RailTurn::maxFrameTime));
		const XMMATRIX view = XMMatrixRotationQuaternion(ApplyAirRoll(orbit));
		const XMVECTOR camRight = view.r[0];
		const XMVECTOR exactUp = view.r[1];
		const XMVECTOR camForward = view.r[2];
		finalCameraUp = exactUp;
		finalCameraAt = XMVectorLerp(previousHeroPos, smoothedHeroPos, alpha);
		finalCameraEye = finalCameraAt - camForward * camRadius;

		float screenOffsetY = 1.335f;

		//посадка на линию
		screenOffsetY -= pose.landingOffset;

		// если камера смотрит сверху/снизу - смещаем пивот в центр - убираем оффсет. но если игрок дивигается - возвращаем (из за инерции)
		const float framing = clamp(FramingWeight() + framingOffset * horizon.Weight(), 0.0f, 1.0f);
		screenOffsetY *= lerp(framing, 1.0f, pose.speed / hero.maxSpeed);

		XMVECTOR localScreenVerticalOffset = exactUp * screenOffsetY;

		// Смещаем точку фокуса и позицию глаза камеры параллельно вдоль экрана
		finalCameraAt = XMVectorAdd(finalCameraAt, localScreenVerticalOffset);
		finalCameraEye = XMVectorAdd(finalCameraEye, localScreenVerticalOffset);

		return calcCameraMatrix(camRight, exactUp, camForward, finalCameraEye);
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

	return max(realDeltaTime, 0.0f);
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
		InputAsm::Set({ topology::triList });
		ConstBuf::Update(ConstBuf::cBuffer::global);

		for (int i = 1;i < 4; i++) {
			ConstBuf::Set((ConstBuf::cBuffer)i, ConstBuf::target::both);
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
		RenderTarget::Set({ texture::mainRT,0 });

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

		Drawer::NullDrawer({ 1,1 });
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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


			Object::Zenith({ .quality = 1 });
			break;
		case 1:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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


			Object::Zenith({ .quality = 1 });
			break;
		case 1:
			BasicCam::camCounter = 0;
			BasicCam::setCamKey({
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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
				.camTime = t * SAMPLES_IN_FRAME * FRAMES_PER_SECOND * Dur,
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

	void UpdateGeminiProgression()
	{
		const float4 playerPos = V2F(hero.pos);

		// СЕГМЕНТ 1: Паркур и развилки
		if (!Object::geminiState.seg2Unlocked)
		{
#if PLATFORM_UI_DEMO
			GameUI::npcInteraction.SetObjectiveText(L"Путь Кастора: доберитесь до голубой звезды");
#endif

			if (length3(playerPos - Object::geminiState.starPositions[13]) < 11.0f)
			{
				Object::UnlockSegment2();
				// Спавним 3 группы жуков во 2-м сегменте
				enemySystem.SpawnSwarm(Object::geminiState.starPositions[11] + float4{ 0, 1.0f, 0, 0 });
				enemySystem.SpawnSwarm(Object::geminiState.starPositions[16] + float4{ 0, 1.0f, 0, 0 });
				enemySystem.SpawnSwarm(Object::geminiState.starPositions[4] + float4{ 0, 1.0f, 0, 0 });
			}
			return;
		}

		// СЕГМЕНТ 2: Бой с жуками
		if (!Object::geminiState.seg3Unlocked)
		{
#if PLATFORM_UI_DEMO
			GameUI::npcInteraction.SetObjectiveText(L"Перемычка: уничтожьте все рои жуков (" + std::to_wstring(enemySystem.swarms.size()) + L")");
#endif

			if (enemySystem.swarms.empty())
			{
				Object::UnlockSegment3();
			}
			return;
		}

		// СЕГМЕНТ 3: Разговор с кубом
		if (!Object::geminiState.seg4Unlocked)
		{
#if PLATFORM_UI_DEMO
			GameUI::npcInteraction.SetObjectiveText(L"Плечо Поллукса: поговорите с Хранителем (клавиша E)");
			if (GameUI::npcInteraction.IsDialogueCompleted())
			{
				Object::UnlockSegment4();
			}
#else
			if (length3(playerPos - Object::geminiState.starPositions[5]) < 11.0f)
			{
				Object::UnlockSegment4();
			}
#endif
			return;
		}

		// СЕГМЕНТ 4: Боссфайт
		if (!hero.victory)
		{
			if (enemySystem.IsQueenAlive())
			{
#if PLATFORM_UI_DEMO
				GameUI::npcInteraction.SetObjectiveText(L"Арена Поллукса: победите Королеву Роя");
#endif
			}
			else
			{
#if PLATFORM_UI_DEMO
				GameUI::npcInteraction.SetObjectiveText(L"Созвездие Близнецов освобождено!");
#endif
				hero.victory = true;
				dx11::Audio::Play("Game_Win");
				Log("BOSS DEFEATED — PLAYER VICTORY!\n");
			}
		}
	}


	cmd(SetHeroParams, int accel, int maxSpeed, int autoBrake, int axisAngleAccel, int maxAxisSpeed, int changeDirSpeed,
		int jumpStartImpulse, int jumpLandingTreshold, int jumpDeAccel, int gravitySpeed, int airSpeedAmp, int autoBrakeAxis,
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

		/*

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
		*/

				// 1. Вызываем initPatches ОДИН РАЗ ЗА КАДР (как было изначально)
		Object::initPatches(hero.pathControl.Time);

#if PLATFORM_UI_DEMO
		{
			const float4 star6 = Object::geminiState.starPositions[5];
			const float4 star4 = Object::geminiState.starPositions[3];
			const float4 diff = star4 - star6;
			const float len = length3(diff);
			const float4 dirBeforeStar6 = len > 0.001f ? (diff / len) : float4{ -1.0f, 0.0f, 0.0f, 0.0f };
			const XMVECTOR npcPosition = F2V(star6 + dirBeforeStar6 * 12.0f) + XMVectorSet(0.0f, 1.5f, 0.0f, 0.0f);
			GameUI::npcInteraction.Initialize(npcPosition);
		}
#endif

		float deltaTime = processTimer();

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
			hero.aiming = false;
			ConstBuf::interp::DeleteExistingTween(hero.bowCharge);
			hero.bowCharge = 0.0f;
		}

		static RailCorner corner;
		static HeroRenderPose previousHeroPose = HeroRenderPose::Capture(hero);
		static HeroRenderPose currentHeroPose = previousHeroPose;
		static HeroRenderPose renderHeroPose = currentHeroPose;
		if (GetActiveWindow() == hWnd && gameCam && !gameUiCapturesInput)
		{
			if (!hero.victory)
			{
				inputController.mouse.processInput();
			}
			else
			{
				inputController.mouse.releaseCursor(true);
			}

			hero.Respawn();
			if (cameraFirstFrame)
			{
				corner = {};
				previousHeroPose = currentHeroPose = HeroRenderPose::Capture(hero);
				gameCamera.UpdateFollow(0.0f, currentHeroPose);
			}

			constexpr float physicsStep = 1.0f / 60.0f;
			static float accumulator = 0.0f;
			accumulator = min(accumulator + deltaTime, 0.1f);
			const DWORD frameTime = GetTickCount();

			bool changedRailFrame = false;
			// --- ФИКСИРОВАННЫЙ ШАГ (ТОЛЬКО ФИЗИКА) ---
			while (accumulator >= physicsStep)
			{
				previousHeroPose = currentHeroPose;
				bool switchedRail = false;
				if (!hero.dead && !hero.victory)
				{
					const XMVECTOR look = gameCamera.GetWorldLookDirection();
					const bool spawning = hero.respawnInProgress;
					hero.pathControl.Process();
					if (!hero.gravity.mode) hero.UpdateForwardInput(look);
					const XMVECTOR oldForwardInput = hero.lineTangent * sign(hero.speedFactor);
					const XMVECTOR oldUp = hero.upVector;
					hero.ProcessMove(physicsStep);
					const DWORD stepTime = frameTime - (DWORD)roundf((accumulator - physicsStep) * 1000.0f);
					hero.ProcessJump(physicsStep, stepTime);
					const int moveInput = (inputController.isForwardPressed() ? 1 : 0) -
						(inputController.isBackwardPressed() ? 1 : 0);

					hero.ProcessAttack(V2F(gameCamera.finalCameraEye),
						V2F(XMVector3Normalize(gameCamera.finalCameraAt - gameCamera.finalCameraEye)));
					hero.ProcessDefense();
					hero.ProcessArrows(enemySystem, physicsStep);

					if (hero.gravity.mode)
					{
						hero.ProcessGravity(physicsStep, look);
						if (hero.gravity.mode)
							hero.OrientHeroTowardsLineInAir(physicsStep);
						else
						{
							switchedRail = !spawning && (hero.turningInAir || hero.lineIndex != hero.lastLineIndex);
							hero.UpdateHeroOnLine(0.0f);
						}
					}
					else
					{
						corner.backward = moveInput < 0;
						switchedRail = hero.TrySwitchAtCrossing(look * (float)moveInput, physicsStep, &corner);
						const int lineBeforeAdvance = hero.lineIndex;
						hero.UpdateHeroOnLine(physicsStep);
						switchedRail |= !hero.gravity.mode && hero.lineIndex != lineBeforeAdvance;
					}
					if (switchedRail)
					{
						hero.RemapForwardInput(look, oldForwardInput, oldUp, moveInput);
						gameCamera.PreserveLookAfterCrossing(look);
					}

					hero.processLanding(physicsStep);
				}

				hero.UpdateCollider();
				hero.UpdateDamageState(physicsStep);
				enemySystem.Update(physicsStep, hero.collider, hero);
				UpdateGeminiProgression();
				CheckVictoryTrigger();
				CheckPlayerEnemyCollisions();
				processAmbient();

				currentHeroPose = HeroRenderPose::Capture(hero);
				currentHeroPose.position += corner.Offset(physicsStep);
				if (cameraFirstFrame)
					previousHeroPose = currentHeroPose;
				if (switchedRail)
				{
					// The orbit angles now use the new rail's frame.
					previousHeroPose.rotation = currentHeroPose.rotation;
					changedRailFrame = true;
				}
				gameCamera.UpdateFollow(physicsStep, currentHeroPose);
				accumulator -= physicsStep;
			}

			const float alpha = accumulator / physicsStep;
			renderHeroPose = HeroRenderPose::Interpolate(previousHeroPose, currentHeroPose, alpha);
			if (!hero.dead && !hero.victory)
			{
				auto& crouch = hero.mesh.playStates[2];
				crouch.currentTime = (1.0f - renderHeroPose.jumpChargeProgress) * crouch.duration;
				const XMMATRIX renderBasis = XMMatrixRotationQuaternion(renderHeroPose.rotation);
				hero.mesh.model = inputController.mouse.getLookMatrix(renderBasis, renderBasis.r[1],
					deltaTime, hero.changeDirSpeed, hero.mesh, changedRailFrame, hero.speedFactor,
					hero.turningInAir, gameCamera.horizon.duration, &corner);
			}

			// Камеру обновляем каждый кадр, чтобы сглаживание было плавным
			gameCamera.constBufSet(gameCamera.UpdateView(deltaTime, renderHeroPose, alpha));

			ConstBuf::interp::UpdateTweens(deltaTime);
			collision::UpdateColliders();
		}
		else
		{
			inputController.mouse.releaseCursor(false);
			inputController.jumpKeyIsDown = false;
			inputController.jumpReleased = false;
			hero.isCharging = false;
			hero.chargeTimer = 0.0f;
			hero.jumpChargeProgress = 1.0f;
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

			//enemySystem.ResetRandomOnLines();

			Enemies::SpawnConfig levelSpawnCfg;
			levelSpawnCfg.swarmCount = 0; // Не спавним случайных врагов в Сегменте 1
			enemySystem.Reset(float4{ 0,0,0,0 }, float4{ 1,0,0,0 }, float4{ 0,0,1,0 }, Enemies::EnemySystem::DefaultSeed, levelSpawnCfg);

			// Спавним босса сразу со старта уровня в центре кольца (звезда №16)
			float4 qp = Object::geminiState.bossCenter;
			qp.y += 2.5f;
			enemySystem.InitializeQueen(qp);

			//блок для спавна в звезде
			//float4 qp = Object::GetStarPos(Object::Queen_STAR);
			//const float QUEEN_SPAWN_OFFSET = 5.0f;   
			//qp.y += QUEEN_SPAWN_OFFSET*2;
			//qp.x += QUEEN_SPAWN_OFFSET;
			//qp.z += QUEEN_SPAWN_OFFSET;
			//блок для спавна на линии
			//
			//int queenLine = -1;
			//float4 qp = Object::GetPathPointBetweenStars(4, 14, 0.5f, &queenLine);   // звёзды 5 и 15
			//qp.y += 2.0f;
			//
			//enemySystem.InitializeQueen(qp);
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


			float4 p = V2F(renderHeroPose.position * 10000.);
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
		hero.DrawShield(deltaTime, renderHeroPose.position);
		hero.DrawBow(deltaTime, renderHeroPose.position);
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


		Object::hero_pos = V2F(renderHeroPose.position);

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

		RenderTarget::Set({ texture::mainRT,0 });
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
