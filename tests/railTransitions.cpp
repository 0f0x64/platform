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

    // A four-way crossing can have either four independent arms or two
    // uninterrupted lines. Exercise the real branch selection from an approach.
    void crossroads(bool through, bool reversed, int turn, float speed, bool changeMind = false, float slope = 0)
    {
        const auto right = XMVectorSet(cosf(slope), sinf(slope), 0, 0);
        const auto center = XMVectorZero();
        Object::starLineList.lineCount = through ? 2 : 4;
        rail(0, -forward * 10, through ? forward * 10 : center);
        auto exit = [&](int id, XMVECTOR a, XMVECTOR b) {
            rail(id, reversed ? b : a, reversed ? a : b);
        };
        if (through) exit(1, -right * 10, right * 10);
        else
        {
            exit(1, center, forward * 10);
            exit(2, center, -right * 10);
            exit(3, center, right * 10);
        }

        hero.ResetRailStep();
        hero.lineIndex = 0;
        const float stride = speed * step;
        hero.pointIndex = (10 - 10.5f * stride) / (through ? 20.f : 10.f);
        hero.speed = speed;
        hero.speedFactor = 1;
        hero.lineTangent = forward;
        hero.railUp = up;
        hero.UpdateHeroOnLine(0);
        auto& mouse = inputController.mouse;
        mouse = {};
        hero.mesh.model = XMMatrixIdentity();
        mouse.getLookMatrix(hero.mesh.model, up, 0, hero.changeDirSpeed, hero.mesh, true, 1);
        RailCorner corner;
        auto previous = hero.pos, heading = forward;
        const auto target = turn ? right * float(turn) : forward;
        const int destination = through ? (turn ? 1 : 0) : (turn < 0 ? 2 : turn > 0 ? 3 : 1);
        for (int tick = 0; tick < 32; ++tick)
        {
            const auto look = changeMind && tick < 10 ? -right : target;
            const bool switched = hero.TrySwitchAtCrossing(look, step, &corner);
            hero.UpdateHeroOnLine(step);
            const auto displayed = hero.pos + corner.Offset(step);
            mouse.yaw = atan2f(-dot3(look, hero.rightVector), dot3(look, hero.lineTangent));
            const auto body = hero.mesh.model.r[2];
            hero.mesh.model = mouse.getLookMatrix(Object::heroOnRails, hero.upVector, step,
                hero.changeDirSpeed, hero.mesh, switched, sign(hero.speed), false, 0, &corner);
            const float distance = (tick - 9.5f) * stride;
            assert(switched == (tick == 10 && destination != 0));
            assert(hero.lineIndex == (tick < 10 ? 0 : destination));
            assert(distance3(hero.pos, (tick < 10 ? forward : target) * distance) < 0.0001f);
            assert(distance3(hero.pos, displayed) < hero.GetRailContactRadius());
            assert(!hero.gravity.mode && !hero.railEndBraking && !hero.railStepTimeLeft);

            const auto movement = displayed - previous;
            assert(distance3(displayed, previous) <= stride * 1.4f);
            if (!changeMind)
            {
                if (!turn) assert(distance3(displayed, hero.pos) == 0);
                if (turn && tick == 9) assert(dot3(displayed, target) > 0.01f);
                assert(dot3(hero.mesh.model.r[2], target) >= dot3(body, target) - 0.0001f);
                if (turn && tick == 10) assert(dot3(hero.mesh.model.r[2], target) > 0.4f);
                assert(dot3(movement, forward) >= -0.0001f && dot3(movement, target) >= -0.0001f);
                assert(distance3(displayed, previous) <= stride + 0.0001f);
                const auto next = XMVector3Normalize(movement);
                assert(dot3(heading, next) > cosf(DegreesToRadians(20)));
                heading = next;
            }
            previous = displayed;
        }
        assert(distance3(hero.pos, previous) < 0.0001f);
        assert(dot3(hero.mesh.model.r[2], target) > 0.999f);
        Object::starLineList.lineCount = 2;
    }

    // A lateral transfer between parallel lines must keep its own timing.
    void separateRails()
    {
        const auto side = XMVectorSet(1, 0, 0, 0);
        rail(0, -forward * 10, forward * 10);
        rail(1, side * 2 - forward * 10, side * 2 + forward * 10);
        hero.ResetRailStep();
        hero.lineIndex = 0;
        hero.pointIndex = 0.5f;
        hero.lineTangent = forward;
        hero.railUp = up;
        hero.speed = 12;
        hero.UpdateHeroOnLine(0);
        RailCorner corner;
        const bool switched = hero.TrySwitchAtCrossing(side, step, &corner);
        assert(switched && hero.railStepTimeLeft == hero_::RailStepDuration);
        for (int tick = 0; tick < 15; ++tick)
        {
            hero.UpdateHeroOnLine(step);
            assert(XMVector3Equal(corner.Offset(step), XMVectorZero()));
        }
        assert(distance3(hero.pos, side * 2 + forward * 3) < 0.0001f);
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
    separateRails();
    for (bool reversed : {false, true})
    {
        for (bool through : {false, true})
            for (float speed : {6.f, 12.f, 19.25f})
            {
                for (int turn : {-1, 0, 1}) crossroads(through, reversed, turn, speed);
                crossroads(through, reversed, 1, speed, false, DegreesToRadians(35));
                crossroads(through, reversed, 0, speed, true);
                crossroads(through, reversed, 1, speed, true);
            }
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
