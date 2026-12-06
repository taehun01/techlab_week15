-- 프롤로그 허브 인트로 시네마틱 스크립트
-- MainMenu에서 새 게임 진입 시 PlayIntroCinematic 플래그가 1.0이면 1회 재생된다.

local Config = {
    FlagKey = "PlayIntroCinematic",
    KurisuMeshPath = "Models/Kurisu/Kurisu.fbx.bin",
    WalkAnimPath = "Models/Kurisu/Animations/Kurisu_Walking.anim.bin",
    IdleAnimPath = "Models/Kurisu/Animations/Kurisu_Idle.anim.bin",
    FootstepSoundPath = "Content/PhotoPuzzle/Audio/Footstep.wav",
    StartLocation = FVector(-1345.0, -640.0, 320.0),
    EndLocation = FVector(-1415.0, -200.0, 320.0),
    PlayerArrivalZ = 420.0,
    WalkSpeed = 146.0,
    FootstepInterval = 0.52,
    FootstepVolume = 0.75,
    CameraOffsetBack = 165.0,
    CameraOffsetRight = 35.0,
    CameraOffsetUp = 175.0,
    CameraLookAtUp = 140.0,
    CameraFOV = 60.0,
    FadeInDuration = 0.6,
    LetterboxAspect = 2.39,
    BlendToFirstPersonTime = 1.0,
    HideKurisuAtBlendRatio = 0.65,
    FinalYaw = 40.0,
    FinalPitch = 0.0,
}

local State = script_state

local function GetFrameDt()
    -- 헤드리스 World->Tick(dt) 환경에서는 EngineTimer::GetDeltaTime()이 0이므로 Tick에서 받은 dt를 우선 사용한다.
    if State.LastDeltaTime and State.LastDeltaTime > 0.0 then
        return State.LastDeltaTime
    end
    return GetDeltaTime()
end

local function ComputeWalkBasis()
    local walkDelta = Config.EndLocation - Config.StartLocation
    local walkDistance = walkDelta:Length()
    local walkForward = walkDistance > 0.001 and (walkDelta / walkDistance) or FVector(1.0, 0.0, 0.0)
    -- 엔진 좌표계(+X Forward, +Y Right, +Z Up) 기준 수평 Right 벡터
    local walkRight = FVector(-walkForward.y, walkForward.x, 0.0)
    local walkRot = FRotator(0.0, 0.0, 0.0)
    walkRot:LookDirection(walkForward)
    return walkDelta, walkDistance, walkForward, walkRight, walkRot
end

local function ComputeCameraTransform(kurisuPos, walkForward, walkRight)
    local camLoc = kurisuPos
        - walkForward * Config.CameraOffsetBack
        + walkRight * Config.CameraOffsetRight
        + FVector(0.0, 0.0, Config.CameraOffsetUp)
    local lookTarget = kurisuPos + FVector(0.0, 0.0, Config.CameraLookAtUp)
    local camRot = FRotator(0.0, 0.0, 0.0)
    camRot:LookDirection(lookTarget - camLoc)
    return camLoc, camRot
end

local function FinishCinematic(bSkipped)
    if not State.Active then
        return
    end
    State.Active = false

    local pawn = GetPlayerPawn()
    if pawn and pawn:IsValid() then
        pawn.Location = FVector(Config.EndLocation.x, Config.EndLocation.y, Config.PlayerArrivalZ)
        SetControlRotation(FRotator(Config.FinalPitch, Config.FinalYaw, 0.0))
        if bSkipped then
            SetViewTargetWithBlend(pawn, 0.0, "Linear")
        end
    end

    SetLetterbox(0.0, 0.0)
    StopCameraFade()

    if State.Kurisu and State.Kurisu:IsValid() then
        State.Kurisu:SetHiddenInGame(true)
        State.Kurisu:Destroy()
    end
    State.Kurisu = nil

    if State.Cam and State.Cam:IsValid() then
        State.Cam:Destroy()
    end
    State.Cam = nil

    SetCinematicMode(false)
end

local function RunSequence()
    if not State.Active then
        return
    end

    -- 첫 프레임 렌더링 직전 페이드 인 시작 (Duration > 0이면 FadeAmount == 1.0 유지 후 Tick에서 감소)
    if Config.FadeInDuration > 0.0 then
        StartCameraFade(1.0, 0.0, Config.FadeInDuration, 0.0, 0.0, 0.0, false)
    else
        StopCameraFade()
    end
    wait_frame()

    local walkDelta, walkDistance, walkForward, walkRight, walkRot = ComputeWalkBasis()
    local walkDuration = (Config.WalkSpeed > 0.0) and (walkDistance / Config.WalkSpeed) or 0.0
    local elapsed = 0.0
    local footstepTimer = 0.0

    while State.Active and elapsed < walkDuration do
        local dt = GetFrameDt()
        elapsed = elapsed + dt
        footstepTimer = footstepTimer + dt

        local t = math.min(elapsed / walkDuration, 1.0)
        local kurisuPos = Config.StartLocation + walkDelta * t

        if State.Kurisu and State.Kurisu:IsValid() then
            State.Kurisu.Location = kurisuPos
            State.Kurisu.Rotation = walkRot
        end

        if State.Cam and State.Cam:IsValid() then
            local camLoc, camRot = ComputeCameraTransform(kurisuPos, walkForward, walkRight)
            State.Cam.Location = camLoc
            State.Cam.Rotation = camRot
        end

        while footstepTimer >= Config.FootstepInterval do
            PlaySoundAtLocation(Config.FootstepSoundPath, kurisuPos, Config.FootstepVolume, 1.0)
            footstepTimer = footstepTimer - Config.FootstepInterval
        end

        wait_frame()
    end

    if not State.Active then
        return
    end

    if State.Kurisu and State.Kurisu:IsValid() then
        State.Kurisu.Location = Config.EndLocation
        State.Kurisu.Rotation = walkRot
        State.Kurisu:PlayAnimation(Config.IdleAnimPath, true)
    end

    local pawn = GetPlayerPawn()
    if pawn and pawn:IsValid() then
        pawn.Location = FVector(Config.EndLocation.x, Config.EndLocation.y, Config.PlayerArrivalZ)
        SetControlRotation(FRotator(Config.FinalPitch, Config.FinalYaw, 0.0))
        SetViewTargetWithBlend(pawn, Config.BlendToFirstPersonTime, "EaseInOut")
    end

    SetLetterbox(0.0, Config.BlendToFirstPersonTime)

    local blendElapsed = 0.0
    while State.Active and blendElapsed < Config.BlendToFirstPersonTime do
        blendElapsed = blendElapsed + GetFrameDt()
        if not State.KurisuHidden and Config.BlendToFirstPersonTime > 0.0
            and (blendElapsed / Config.BlendToFirstPersonTime) >= Config.HideKurisuAtBlendRatio then
            State.KurisuHidden = true
            if State.Kurisu and State.Kurisu:IsValid() then
                State.Kurisu:SetHiddenInGame(true)
            end
        end
        wait_frame()
    end

    if State.Active then
        FinishCinematic(false)
    end
end

function BeginPlay()
    if GetGameValue(Config.FlagKey, 0.0) ~= 1.0 then
        return
    end
    SetGameValue(Config.FlagKey, 0.0)

    local _, _, walkForward, walkRight, walkRot = ComputeWalkBasis()

    State.Active = true
    State.LastDeltaTime = 0.0
    State.KurisuHidden = false

    SetCinematicMode(true)
    StartCameraFade(1.0, 1.0, 0.0, 0.0, 0.0, 0.0, true)
    SetLetterbox(Config.LetterboxAspect, 0.0)

    State.Kurisu = SpawnSkeletalMesh(Config.KurisuMeshPath, Config.StartLocation, walkRot)
    State.Kurisu:PlayAnimation(Config.WalkAnimPath, true)

    local camLoc, camRot = ComputeCameraTransform(Config.StartLocation, walkForward, walkRight)
    State.Cam = SpawnCameraActor(camLoc, camRot, Config.CameraFOV)
    SetViewTargetWithBlend(State.Cam, 0.0, "Linear")

    StartCoroutine(RunSequence)
end

function Tick(dt)
    State.LastDeltaTime = dt
    if State.Active and (IsKeyPressed("Space") or IsKeyPressed("Escape")) then
        FinishCinematic(true)
    end
end

function EndPlay()
    if State.Active then
        FinishCinematic(true)
    end
end

function OnReload()
    if State.Active then
        FinishCinematic(true)
    end
end
