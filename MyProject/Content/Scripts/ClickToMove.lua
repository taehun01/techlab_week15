local traceDistance = 100000.0
local inputState = script_state

local function enableClickInput()
    local captureMode = GetMouseCaptureMode()
    if captureMode == nil then
        return false
    end

    local worldClickWasEnabled = IsWorldClickEnabled()
    if not SetWorldClickEnabled(true) then
        return false
    end
    if not SetMouseCaptureMode("NoCapture") then
        SetWorldClickEnabled(worldClickWasEnabled)
        return false
    end

    inputState.previousCaptureMode = captureMode
    inputState.previousWorldClick = worldClickWasEnabled
    SetIgnoreLookInput(true)
    return true
end

function BeginPlay()
    if IsPlayerControlled() then
        enableClickInput()
    end
end

function Tick(dt)
    if not IsPlayerControlled() then
        return
    end
    if inputState.previousCaptureMode == nil and not enableClickInput() then
        return
    end

    local x, y = ConsumeCursorClick()
    if x == nil or y == nil then
        return
    end

    local origin, direction = ScreenToWorldRay(x, y)
    if origin == nil or direction == nil then
        return
    end

    local hit = LineTrace(origin, origin + direction * traceDistance, "Visibility", obj)
    if hit == nil or hit.ImpactNormal.z <= 0.0 then
        return
    end

    local result = MoveToLocation(hit.ImpactPoint)
    if result ~= "Success" then
        print("[ClickToMove] " .. result)
    end
end

function EndPlay()
    if inputState.previousCaptureMode == nil then
        return
    end

    SetIgnoreLookInput(false)
    SetWorldClickEnabled(inputState.previousWorldClick)
    SetMouseCaptureMode(inputState.previousCaptureMode)
    inputState.previousCaptureMode = nil
    inputState.previousWorldClick = nil
end
