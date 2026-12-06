VIEW_HALF_ANGLE_DEG = 75.0
MAX_PLAYER_Z_DIFF = 130.0
CANDIDATE_OFFSETS = {
    {260, 0},
    {220, 0},
    {300, 0},
    {250, 90},
    {250, -90},
    {180, 120},
    {180, -120},
}

function EvaluateWarp(ctx)
    if ctx.isRewinding then
        return false, nil
    end

    if ctx.pathStatus ~= "NoPath" and ctx.pathStatus ~= "Blocked" then
        return false, nil
    end

    if ctx.distance < ctx.warpDistance or ctx.unreachableDuration < ctx.warpDelay then
        return false, nil
    end

    local viewCosThreshold = math.cos(math.rad(VIEW_HALF_ANGLE_DEG))
    local playerForward = ctx.playerForward:Normalize()
    if playerForward:Length() < 0.001 then
        playerForward = FVector(1.0, 0.0, 0.0)
    end

    local toCat = ctx.catLocation - ctx.playerEyeLocation
    if toCat:Length() > 0.001 then
        if toCat:Normalize():Dot(playerForward) >= viewCosThreshold then
            return false, nil
        end
    end

    local flatForward = FVector(playerForward.x, playerForward.y, 0.0)
    if flatForward:Length() > 0.001 then
        flatForward = flatForward:Normalize()
    else
        flatForward = FVector(1.0, 0.0, 0.0)
    end
    local flatRight = FVector(-flatForward.y, flatForward.x, 0.0)

    local feetZ = ctx.playerLocation.z - 100.0
    for _, offset in ipairs(CANDIDATE_OFFSETS) do
        local back = offset[1]
        local side = offset[2]
        local base = ctx.playerLocation - flatForward * back + flatRight * side
        local candidate = FVector(base.x, base.y, ctx.playerLocation.z - 90.0)

        local projected = ProjectPointToNavigation(candidate, ctx.agentRadius, ctx.agentHeight, 100.0, 140.0)
        if projected ~= nil then
            if math.abs(projected.z - feetZ) <= MAX_PLAYER_Z_DIFF then
                local toProjected = projected - ctx.playerEyeLocation
                local isOutsideView = true
                if toProjected:Length() > 0.001 then
                    isOutsideView = toProjected:Normalize():Dot(playerForward) < viewCosThreshold
                end
                if isOutsideView then
                    return true, projected
                end
            end
        end
    end

    return false, nil
end
