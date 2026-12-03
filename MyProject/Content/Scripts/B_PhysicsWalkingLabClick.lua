function BeginPlay()
    -- 실험 씬에서만 자유 커서와 우클릭 선택 활성화
    if not SetMouseCaptureMode("NoCapture") then
        print("[B Pick] NoCapture 설정 실패")
        return
    end
    if not SetWorldClickEnabled(true) then
        print("[B Pick] 우클릭 선택 설정 실패")
        return
    end

    SetShowMouseCursor(true)
    SetIgnoreLookInput(true)
    print("[B Pick] ready")
end

function Tick(dt)
    -- 이번 프레임에 전달된 우클릭을 한 번만 소비
    local x, y = ConsumeCursorClick()
    if x == nil or y == nil then
        return
    end

    -- 마지막 렌더 뷰에서 클릭 픽셀을 지나는 월드 레이 생성
    local origin, direction = ScreenToWorldRay(x, y)
    if origin == nil or direction == nil then
        print("[B Pick] 레이 생성 실패")
        return
    end

    -- Visibility의 첫 히트가 이 스크립트를 붙인 실험 바닥인지 확인
    local hit = LineTrace(origin, origin + direction * 100000.0, "Visibility")
    if hit == nil or hit.Actor == nil or hit.Actor.UUID ~= obj.UUID then
        print("[B Pick] 실험 바닥 히트 없음")
        return
    end

    local point = hit.ImpactPoint
    print(string.format("[B Pick] ImpactPoint=(%.2f, %.2f, %.2f)", point.x, point.y, point.z))
end
