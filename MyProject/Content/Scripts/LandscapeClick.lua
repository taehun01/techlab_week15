-- 최대 피킹 처리 거리
local TraceDistance = 100000.0

-- 탑다운 카메라 설정
local CameraPitch = 60.0        -- 내려다보는 각도 (+가 아래, 90이면 수직 탑뷰)
local CameraYaw = 0.0           -- 카메라가 바라보는 월드 방향 (캐릭터가 돌아도 고정)
local DefaultArmLength = 1200.0 -- 시작 거리 (cm)
local MinArmLength = 400.0      -- 최대 줌인
local MaxArmLength = 3000.0     -- 최대 줌아웃
local ZoomStep = 0.85           -- 휠 한 칸당 거리 배율 (위로 굴리면 x0.85, 아래로 굴리면 /0.85)
local ZoomInterpSpeed = 10.0    -- 목표 거리로 따라가는 속도

local function Clamp(Value, Min, Max)
    if Value < Min then return Min end
    if Value > Max then return Max end
    return Value
end

-- 플레이어 캐릭터의 스프링암을 탑다운 고정 각도로 바꾼다. 캐릭터가 아직 없으면 false.
local function SetupTopDownCamera()
    local pawn = GetPlayerPawn()
    if pawn == nil or not pawn:HasComponent("USpringArmComponent") then
        return false
    end
    pawn:SetCameraArmFixedRotation(FRotator(CameraPitch, CameraYaw, 0.0))
    pawn:SetCameraArmLength(DefaultArmLength)
    pawn:ResetCameraLag()

    script_state.Pawn = pawn
    script_state.TargetArmLength = DefaultArmLength
    return true
end

-- 휠 입력으로 목표 거리를 바꾸고, 실제 팔 길이를 부드럽게 따라가게 한다.
local function UpdateZoom(dt)
    local pawn = script_state.Pawn
    if pawn == nil or not pawn:IsValid() then
        script_state.Pawn = nil
        return
    end

    local wheel = ConsumeMouseWheel()
    if wheel ~= 0 then
        script_state.TargetArmLength = Clamp(script_state.TargetArmLength * (ZoomStep ^ wheel),
            MinArmLength, MaxArmLength)
    end

    local current = pawn:GetCameraArmLength()
    local target = script_state.TargetArmLength
    local alpha = math.min(1.0, dt * ZoomInterpSpeed)
    pawn:SetCameraArmLength(current + (target - current) * alpha)
end

-- 우클릭한 지형 지점으로 캐릭터를 이동시킨다.
local function UpdateClickMove()
    -- 뷰포트 내의 적절한 좌표 소비
    local x, y = ConsumeCursorClick()
    if x == nil or y == nil then
        return
    end
    -- 클릭 좌표 기반 월드 레이
    local origin, direction = ScreenToWorldRay(x, y)
    if origin == nil or direction == nil then
        return
    end
    -- 월드 레이 트레이스를 통해 비지블 상태인 오브젝트 피킹
    local hit = LineTrace(origin, origin + direction * TraceDistance, "Visibility")
    if hit == nil or hit.Component == nil then
        return
    end
    -- 랜드스케이프컴포넌트만 피킹 가능
    if not hit.Component:IsA("ULandscapeComponent") then
        return
    end
    -- 레이트레이스 힛 결과 좌표, 노말 벡터 출력
    local point = hit.ImpactPoint
    local normal = hit.ImpactNormal
    print(string.format("[Landscape Pick] ImpactPoint=(%.2f, %.2f, %.2f) ImpactNormal=(%.3f, %.3f, %.3f)",
        point.x, point.y, point.z, normal.x, normal.y, normal.z))
    -- 힛 결과 좌표로 이동 요청
    MoveToLocation(point)
end

function BeginPlay ()
    -- 커서/우클릭 설정 상태 체크
    script_state.bPickingReady = false
    script_state.Pawn = nil
    script_state.TargetArmLength = DefaultArmLength

    -- 월드 클릭 가능 설정
    if not SetWorldClickEnabled(true) then
        print("[Landscape Pick Lua] 우클릭 피킹 설정 실패")
        return
    end
    -- PIE창 마우스 캡처 불가 설정
    if not SetMouseCaptureMode("NoCapture") then
        SetWorldClickEnabled(false)
        print("[Landscape Pick Lua] 캡쳐 모드: NoCapture 설정 실패")
        return
    end
    -- 마우스 커서 가시화/우클릭 설정. 마우스 이동으로 카메라가 돌지 않게 보기 입력을 막는다.
    SetShowMouseCursor(true)
    SetIgnoreLookInput(true)
    script_state.bPickingReady = true

    -- 캐릭터가 지형보다 늦게 BeginPlay될 수 있으므로 실패하면 Tick에서 다시 시도한다
    SetupTopDownCamera()
end

function Tick (dt)
    -- 피킹 가능한 상태일때만 Tick 호출
    if not script_state.bPickingReady then
        return
    end

    if script_state.Pawn == nil then
        SetupTopDownCamera()
    end
    UpdateZoom(dt)
    UpdateClickMove()
end
