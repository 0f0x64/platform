// From the repository root in a Developer Command Prompt after building Editor_Debug:
// msbuild fx\fx.vcxproj /t:TestRailTransitions /p:Configuration=Editor_Debug /p:Platform=Win32 /p:ForceImportBeforeCppTargets="%CD%\tests\railTransitions.targets"
#include "../fx/main.cpp"
#include <cassert>

namespace
{
    constexpr float step = 1.0f / 60;
    const XMVECTOR up = XMVectorSet(0, 1, 0, 0);
    const XMVECTOR forward = XMVectorSet(0, 0, 1, 0);

    float distance3(XMVECTOR a, XMVECTOR b) { return XMVectorGetX(XMVector3Length(a - b)); }
    float dot3(XMVECTOR a, XMVECTOR b) { return XMVectorGetX(XMVector3Dot(a, b)); }
    float rollStep(XMVECTOR from, XMVECTOR to, XMVECTOR axis)
    {
        return atan2f(dot3(axis, XMVector3Cross(from, to)), dot3(from, to));
    }

    void rail(int index, XMVECTOR a, XMVECTOR b)
    {
        auto& line = Object::starLineList.line[index];
        line.pointCount = 2;
        line.point[0] = V2F(a);
        line.point[1] = V2F(b);
        Object::BuildLineAABB(line);
    }

    // At a corner only the displayed position is rounded. Spend the same
    // distance on the rails regardless of the ordering of the exit points.
    void corner(bool reversed)
    {
        const auto side = XMVectorSet(1, 0, 0, 0);
        const auto origin = XMVectorZero();
        rail(0, -forward * 10, origin);
        rail(1, reversed ? side * 10 : origin, reversed ? origin : side * 10);
        hero.lineIndex = 0;
        hero.pointIndex = 0.99f;
        hero.speed = 12;
        hero.lineTangent = forward;
        hero.railUp = up;
        hero.ResetRailStep();
        hero.UpdateHeroOnLine(0);
        assert(hero.TrySwitchAtCrossing(side, step));
        RailCorner blend;
        blend.Begin(forward * 12, hero, step);
        hero.UpdateHeroOnLine(step);
        assert(distance3(hero.pos, side * 0.1f) < 0.0001f);
        auto offset = blend.Offset(step);
        assert(dot3(offset, forward) > 0 && dot3(offset, side) < 0);
        for (int i = 0; i < 8; ++i)
        {
            assert(distance3(offset, origin) < 0.21f);
            offset = blend.Offset(step);
        }
        assert(XMVector3Equal(offset, origin));
    }

    // Disjoint rails. Look across the gap for a side step, or along the
    // destination for a close crossing that consumes part of the travel budget.
    void transfer(bool reversed, XMVECTOR direction, float separation, float speed = 12)
    {
        const auto side = XMVectorSet(1, 0, 0, 0);
        const bool parallel = XMVector3Equal(direction, forward);
        const auto gap = (parallel ? side : up) * separation;
        const auto span = direction * (reversed ? -20.f : 20.f);
        rail(0, -forward * 20, forward * 20);
        rail(1, gap - span, gap + span);
        hero.gravity.mode = hero.jump = hero.isCharging = false;
        hero.lineIndex = 0;
        hero.pointIndex = 0.5f;
        hero.speed = speed;
        hero.speedFactor = 1;
        hero.lineTangent = forward;
        hero.railUp = up;
        hero.ResetRailStep();
        hero.UpdateHeroOnLine(0);
        const bool close = separation < hero.GetRailContactRadius();
        const auto aim = parallel || close ? side : up + side * 0.3f;
        assert(hero.TrySwitchAtCrossing(aim, step) && hero.lineIndex == 1);
        assert(close ? hero.crossingDistanceLeft > 0 : hero.railStepTimeLeft > 0);
        RailCorner blend;
        auto velocity = forward * speed;
        auto displayed = hero.pos;
        blend.Begin(velocity, hero, step);
        for (int tick = 0; tick < 18; ++tick)
        {
            hero.UpdateHeroOnLine(step);
            const auto next = hero.pos + blend.Offset(step);
            const auto nextVelocity = (next - displayed) / step;
            // A one-tick right-angle turn would change velocity by 1.41 times the speed.
            assert(distance3(nextVelocity, velocity) < 0.85f * speed);
            assert(distance3(next, hero.pos) <= hero.GetRailContactRadius());
            if (tick == 0) assert(dot3(nextVelocity, forward) > 0.5f * speed);
            velocity = nextVelocity;
            displayed = next;
        }
        assert(distance3(displayed, hero.pos) < 0.0001f);
        assert(distance3(hero.pos, gap + direction * (18 * speed * step - (close ? separation : 0))) < 0.0001f);
        assert(!hero.gravity.mode && hero.lineIndex == 1);
    }

    // Riding off a curled tip without jumping must preserve the direction
    // of the last edge, even when it points back towards the approach.
    void geminiRunOff()
    {
        Object::initPatches(0);
        assert(Object::starLineList.lineCount >= 12);
        assert(Object::geminiState.parkourSettings.gapBendLength == 0.f);
        for (int i = 0; i < 12; ++i)
        {
            const auto& line = Object::starLineList.line[i];
            const int dir = i % 2 == 0 ? 1 : -1;
            const int tip = dir > 0 ? line.pointCount - 1 : 0;
            const int count = dir > 0 ? line.endBendPoints : line.startBendPoints;
            assert(count > 1);
            const int joint = tip - dir * count;
            const auto at = [&](int j) { return F2V(line.point[j]); };
            const auto entry = XMVector3Normalize(at(joint + dir) - at(joint));
            const auto exit = XMVector3Normalize(at(tip) - at(tip - dir));
            assert(fabsf(dot3(entry, exit) - cosf(DegreesToRadians(162))) < 0.001f);

            hero.ResetRailStep();
            hero.gravity.mode = hero.railEndFlight = hero.fellOffLine = false;
            hero.lineIndex = i;
            hero.pointIndex = float(joint);
            hero.maxSpeed = 19.25f;
            hero.speed = 10.f * dir;
            hero.speedFactor = float(dir);
            hero.railUp = up;
            hero.lineTangent = entry * float(dir);
            hero.UpdateHeroOnLine(0);
            for (int tick = 0; tick < 60 && !hero.gravity.mode; ++tick)
                hero.UpdateHeroOnLine(step);
            assert(hero.fellOffLine && hero.railEndFlight && hero.railEndTargetLine < 0);
            assert(distance3(hero.departureVelocity, exit * 10.f) < 0.001f);
            assert(dot3(hero.pos - at(tip), exit) >= -0.0001f);
        }
    }

    // On a high jump the body can be almost upright at contact while
    // the camera still needs the entire landing interval.
    void shortLandingTurn()
    {
        RailTurn turn;
        const float angle = DegreesToRadians(7), rate = DegreesToRadians(300);
        turn.Begin(XMQuaternionRotationAxis(forward, angle), XMQuaternionIdentity(),
            0.46f, -forward * rate, 0.18f);
        constexpr float dt = 0.001f;
        turn.Advance(dt);
        float remaining = angle * turn.Weight();
        assert(fabsf((angle - remaining) / dt - rate) < 0.03f * rate);
        for (int i = 0; i < 12; ++i)
        {
            turn.Advance(step);
            const float next = angle * turn.Weight();
            assert(next >= 0 && next <= remaining);
            remaining = next;
        }
        assert(remaining == 0.f);
    }

    void consecutiveTransfers()
    {
        gameCamera_ camera;
        cameraFirstFrame = true;
        HeroRenderPose pose{XMVectorZero(), XMQuaternionIdentity(), 0, 0, 1, 1};
        camera.UpdateFollow(0, pose);
        camera.UpdateView(0, pose, 0);
        for (auto target : {XMMatrixRotationZ(PI), XMMatrixRotationX(0.9f), XMMatrixRotationX(PI / 2)})
        {
            const auto eye = camera.finalCameraEye, horizon = camera.finalCameraUp;
            Object::heroOnRails = target;
            pose.rotation = XMQuaternionRotationMatrix(target);
            camera.PreserveLookAfterCrossing(camera.GetWorldLookDirection());
            camera.UpdateFollow(step, pose);
            camera.UpdateView(0.2f, pose, 0);
            assert(distance3(eye, camera.finalCameraEye) < 0.0001f);
            assert(distance3(horizon, camera.finalCameraUp) < 0.0001f);
            camera.UpdateView(step, pose, 0);
            assert(dot3(horizon, camera.finalCameraUp) > 0.99f);
            for (int i = 0; i < 6; ++i) camera.UpdateView(step, pose, 0);
        }
    }

    void jump(int fps, bool reversed, bool loseTarget, float pitch = 0, float yaw = 0)
    {
        rail(0, -forward * 100, forward * 100);
        const auto span = forward * (reversed ? -100.f : 100.f);
        rail(1, up * 6 - span, up * 6 + span);
        hero.lineIndex = 0;
        hero.pointIndex = 0.5f;
        hero.lineTangent = forward;
        hero.railUp = up;
        hero.speed = 5;
        hero.speedFactor = 1;
        hero.gravity.speed = 0.88f;
        hero.jumpStartImpulse = 30.53f;
        hero.jumpDeAccel = 0.9f;
        hero.landingCoef = 1;
        hero.UpdateHeroOnLine(0);
        inputController.mouse = {};
        inputController.mouse.pitch = DegreesToRadians(pitch);
        inputController.mouse.yaw = DegreesToRadians(yaw);
        inputController.jumpReleased = true;
        inputController.releasedJumpDownTime = 0;
        inputController.jumpKeyUpTime = 600;
        hero.mesh.model = XMMatrixIdentity();
        gameCamera_ camera;
        camera.rotInertion = 10;
        cameraFirstFrame = true;
        auto pose = HeroRenderPose::Capture(hero), previous = pose;
        camera.UpdateFollow(0, pose);
        camera.UpdateView(0, pose, 0);
        const auto gaze = camera.GetWorldLookDirection(), horizon = camera.finalCameraUp;
        int ticks = 0;
        bool turned = false;
        bool landed = false;
        float cameraRate = 0, bodyRate = 0;
        for (int frame = 0; frame < 3 * fps; ++frame)
        {
            bool contact = false;
            ticks += 60;
            while (ticks >= fps)
            {
                previous = pose;
                const auto look = camera.GetWorldLookDirection();
                hero.ProcessJump(step, 601);
                if (hero.gravity.mode)
                {
                    if (loseTarget && dot3(hero.upVector, up) < 0)
                        rail(1, up * 100 - span, up * 100 + span);
                    hero.ProcessGravity(step, look);
                    if (hero.gravity.mode)
                    {
                        hero.OrientHeroTowardsLineInAir(step);
                        turned |= hero.turningInAir;
                    }
                    else
                    {
                        assert(hero.turningInAir);
                        hero.UpdateHeroOnLine(0);
                        hero.RemapForwardInput(look, forward, up, 1);
                        camera.PreserveLookAfterCrossing(look);
                        contact = true;
                    }
                }
                else hero.UpdateHeroOnLine(step);
                pose = HeroRenderPose::Capture(hero);
                if (contact) previous.rotation = pose.rotation;
                camera.UpdateFollow(step, pose);
                ticks -= fps;
            }
            const float alpha = float(ticks) / fps;
            const auto shown = HeroRenderPose::Interpolate(previous, pose, alpha);
            const auto basis = XMMatrixRotationQuaternion(shown.rotation);
            const auto oldBody = hero.mesh.model.r[1], oldHorizon = camera.finalCameraUp;
            hero.mesh.model = inputController.mouse.getLookMatrix(basis, basis.r[1], 1.f / fps,
                hero.changeDirSpeed, hero.mesh, contact, hero.speedFactor, hero.turningInAir, camera.horizon.duration);
            camera.UpdateView(1.f / fps, shown, alpha);
            assert(dot3(camera.GetWorldLookDirection(), gaze) > 0.999f);
            assert(dot3(camera.finalCameraUp, oldHorizon) > cosf(DegreesToRadians(420.f / fps)));
            assert(dot3(hero.mesh.model.r[1], oldBody) > cosf(DegreesToRadians(610.f / fps)));

            const float nextCameraRate = rollStep(oldHorizon, camera.finalCameraUp, gaze) * fps;
            const float nextBodyRate = rollStep(oldBody, hero.mesh.model.r[1], forward) * fps;
            // This jump accelerates until touchdown. Looking up or across
            // the rail must not introduce a slowdown midway through the roll.
            if (!loseTarget && !landed && !contact)
                assert(fabsf(nextCameraRate) + 0.001f >= fabsf(cameraRate));
            if (contact && !loseTarget)
            {
                // A zero-speed frame at contact used to restart both turns.
                assert(fabsf(cameraRate) > DegreesToRadians(280));
                assert(fabsf(bodyRate) > DegreesToRadians(280));
                assert(fabsf(nextCameraRate - cameraRate) < DegreesToRadians(20));
                assert(fabsf(nextBodyRate - bodyRate) < DegreesToRadians(20));
                landed = true;
            }
            if (landed)
            {
                // No second acceleration, reversal or delayed camera-only finish.
                assert(fabsf(nextCameraRate) <= fabsf(cameraRate) + 0.001f);
                assert(fabsf(nextBodyRate) <= fabsf(bodyRate) + 0.001f);
                assert(nextCameraRate * cameraRate >= -0.0001f && nextBodyRate * bodyRate >= -0.0001f);
                if (fabsf(nextBodyRate) < 0.001f) assert(distance3(camera.finalCameraUp, -horizon) < 0.001f);
            }
            cameraRate = nextCameraRate;
            bodyRate = nextBodyRate;
        }
        assert(loseTarget || landed);
        assert(turned && !hero.gravity.mode && hero.lineIndex == (loseTarget ? 0 : 1));
        assert(dot3(camera.finalCameraUp, horizon) * (loseTarget ? 1.f : -1.f) > 0.999f);
        assert(hero.speedFactor * hero.speed > 0);
    }
}

int main()
{
    Object::starLineList.lineCount = 2;
    hero.mesh.playStates.resize(16);
    hero.respawnInProgress = hero.gravity.mode = false;
    shortLandingTurn();
    consecutiveTransfers();
    for (bool reversed : {false, true})
    {
        corner(reversed);
        const auto side = XMVectorSet(1, 0, 0, 0);
        transfer(reversed, forward, 2.f);
        transfer(reversed, side, 1.5f);
        transfer(reversed, side, 0.5f);
        transfer(reversed, XMVector3Normalize(side - forward), 1.5f, 19.25f);
        for (int fps : {30, 60, 144})
        {
            for (bool loseTarget : {false, true}) jump(fps, reversed, loseTarget);
            jump(fps, reversed, false, -75);
            jump(fps, reversed, false, 75);
            jump(fps, reversed, false, 0, 85);
        }
    }
    geminiRunOff();
    puts("Rail transitions passed");
}
