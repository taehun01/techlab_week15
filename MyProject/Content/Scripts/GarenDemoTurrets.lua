-- 플레이어가 Init/Tick/Clear를 호출한다. 가렌과 미니언은 공유 표로 공격한다.
-- 모든 상태/타게팅/투사체/표시는 Lua에서 관리하며 엔진 바인딩은 추가하지 않는다.
local T = { List = {}, Shots = {} }
local Layout = Require("Content/Scripts/GarenDemoLayout.lua")
local Other = { Blue = "Red", Red = "Blue" }
local Names = { Blue = "GarenPlayer", Red = "GarenBot" }
local K = 1.8
T.Radius = 220 * K
T.Range = 775 * K
T.MaxHP = 3000
local AttackInterval, FlightTime = 1.2, 0.35

local function Distance(A, B)
	return FVector(A.x - B.x, A.y - B.y, 0):Length()
end

local function Destroy(Actor)
	if Actor and Actor:IsValid() then Actor:Destroy() end
end

function T.Alive(Turret)
	return Turret ~= nil and not Turret.Dead and Turret.Actor ~= nil and Turret.Actor:IsValid()
end

function T.Attackable(Structure)
	if not T.Alive(Structure) then return false end
	if Structure.Kind == "Nexus" then
		local Lanes,AliveLanes={},{}
		for _, Turret in ipairs(T.List) do
			if Turret.Kind == "Turret" and Turret.Team == Structure.Team then
				local Lane=Turret.Lane or "Mid"
				Lanes[Lane]=true
				if T.Alive(Turret) then AliveLanes[Lane]=true end
			end
		end
		-- 한 라인의 세 포탑을 모두 밀면 넥서스 보호가 해제된다.
		for Lane in pairs(Lanes) do if not AliveLanes[Lane] then return true end end
		return next(Lanes)==nil
	end
	return true
end

function T.Clear()
	for _, Shot in ipairs(T.Shots) do Destroy(Shot.Actor) end
	for _, Turret in ipairs(T.List) do
		Destroy(Turret.Actor)
		Destroy(Turret.Label)
	end
	T.List, T.Shots = {}, {}
	T.E, T.Minions = nil, nil
	T.Winner = nil
end

function T.Init(Engine, Minions)
	T.Clear()
	T.E, T.Minions, T.Clock = Engine, Minions, 0
	T.MaxRadius=T.Radius
	T.FX = Require("Content/Scripts/GarenDemoFX.lua")(Engine)
	Engine.SetGameValue("GarenDemo.Winner", 0)
	Engine.SetGameValue("GarenDemo.FirstBlood",0)
	local Definitions = {}
	for _, Definition in ipairs(Layout.Turrets) do
		Definitions[#Definitions + 1] = { Team = Definition.Team, Location = Definition.Location, Kind = "Turret",
			Lane=Definition.Lane,Tier=Definition.Tier,Radius=Definition.Radius,BoundsMin=Definition.BoundsMin,BoundsMax=Definition.BoundsMax }
	end
	for _, Team in ipairs({ "Blue", "Red" }) do
		local Nexus=Layout.Nexuses[Team]
		Definitions[#Definitions + 1] = { Team = Team, Location = Nexus.Location, Kind = "Nexus",Radius=Nexus.Radius,BoundsMin=Nexus.BoundsMin,BoundsMax=Nexus.BoundsMax }
	end
	for _, Definition in ipairs(Definitions) do
		local Color = Definition.Team == "Blue" and T.FX.Blue or T.FX.Red
		local At = Definition.Location
		local Radius=Definition.Radius or T.Radius
		T.MaxRadius=math.max(T.MaxRadius,Radius)
		local Height=Definition.BoundsMax and Definition.BoundsMax.z or 1150
		local Turret = {
			Team = Definition.Team, Location = At, HP = T.MaxHP, MaxHP = T.MaxHP,
			Kind = Definition.Kind, NextAttack = 0,Lane=Definition.Lane,Tier=Definition.Tier,
			Radius=Radius,BoundsMin=Definition.BoundsMin,BoundsMax=Definition.BoundsMax,Height=Height,
			-- 클릭 충돌 없는 바닥 링. 기존 맵 포탑에 논리적 공격 대상을 부여한다.
			Actor = T.FX.Spawn("Plane", At + FVector(0, 0, 12), nil,
				Radius * 2 / 100, Color, 0.7, T.FX.Tex.Ring),
		}
		T.List[#T.List + 1] = Turret
	end
end

function T.Nearest(Team, At, Range)
	local Best, Gap = nil, Range or math.huge
	for _, Turret in ipairs(T.List) do
		local D = Distance(At, Turret.Location)
		if Turret.Team ~= Team and T.Attackable(Turret) and D <= Gap then Best, Gap = Turret, D end
	end
	return Best, Gap
end

-- 모서리에서는 반지름보다 실제 건물 외곽이 더 멀다. 접근 방향의 사각 경계를 사용한다.
function T.SurfaceRadius(Tower,At)
	if not Tower.BoundsMin then return Tower.Radius or T.Radius end
	local D=FVector(At.x-Tower.Location.x,At.y-Tower.Location.y,0)
	local Length=D:Length()
	if Length<1 then return Tower.Radius or T.Radius end
	local X=math.max(math.abs(Tower.BoundsMin.x-Tower.Location.x),math.abs(Tower.BoundsMax.x-Tower.Location.x))
	local Y=math.max(math.abs(Tower.BoundsMin.y-Tower.Location.y),math.abs(Tower.BoundsMax.y-Tower.Location.y))
	return math.min(math.abs(D.x)>0.001 and X*Length/math.abs(D.x) or math.huge,
		math.abs(D.y)>0.001 and Y*Length/math.abs(D.y) or math.huge)
end

function T.Pick(Team, At)
	local Best,Gap=nil,math.huge
	for _,Tower in ipairs(T.List) do
		local D=Distance(At,Tower.Location)
		if Tower.Team~=Team and T.Attackable(Tower) and D<=(Tower.Radius or T.Radius)+160 and D<Gap then Best,Gap=Tower,D end
	end
	return Best
end

function T.PickRay(Team,Origin,Direction,Hit)
	local Best,BestT=nil,math.huge
	local HitT=Hit and (Hit.ImpactPoint-Origin):Length() or math.huge
	for _,Tower in ipairs(T.List) do
		if Tower.Team~=Team and T.Attackable(Tower) and Tower.BoundsMin then
			local Near,Far=0,math.huge
			for _,Axis in ipairs({"x","y","z"}) do
				local D=Direction[Axis]
				if math.abs(D)<0.00001 then
					if Origin[Axis]<Tower.BoundsMin[Axis] or Origin[Axis]>Tower.BoundsMax[Axis] then Far=-1 end
				else
					local A=(Tower.BoundsMin[Axis]-Origin[Axis])/D
					local B=(Tower.BoundsMax[Axis]-Origin[Axis])/D
					Near=math.max(Near,math.min(A,B));Far=math.min(Far,math.max(A,B))
				end
			end
			if Near<=Far and Far>0 and Near<=HitT+30 and Near<BestT then Best,BestT=Tower,Near end
		end
	end
	return Best
end

function T.Damage(Turret, Amount)
	if T.Winner or not T.Attackable(Turret) or Amount <= 0 then return false end
	Turret.HP = math.max(0, Turret.HP - Amount)
	T.FX.FloatText(tostring(math.floor(Amount + 0.5)), Turret.Location + FVector(0, 0, 850), 70, 100, 0.6)
	if Turret.HP <= 0 then
		Turret.Dead, Turret.Target, Turret.Aggro = true, nil, nil
		Turret.Actor:SetEffectColor(0.4, 0.4, 0.4, 0.25)
		T.FX.Flash(Turret.Location + FVector(0, 0, 650), T.FX.Gold, 900, 0.6)
		if Turret.Kind == "Nexus" then
			T.Winner = Other[Turret.Team]
			T.E.SetGameValue("GarenDemo.Winner", T.Winner == "Blue" and 1 or 2)
		end
	end
	return Turret.Dead == true
end

local function Champion(Team)
	if T.E.GetGameValue("GarenDemo." .. Team .. ".Alive", 0) < 0.5 then return nil end
	local Actor = T.E.GetActorByName(Names[Team])
	return Actor and Actor:IsValid() and Actor or nil
end

local function TargetAt(Target)
	if Target == nil then return nil end
	if Target.Minion then
		return T.Minions.Alive(Target.Minion) and Target.Minion.Actor.Location or nil
	end
	local Actor = Champion(Target.Team)
	return Actor and Actor.Location or nil
end

local function InRange(Turret, Target)
	local At = TargetAt(Target)
	return At ~= nil and Distance(At, Turret.Location) <= T.Range
end

-- 포탑 사거리에서 아군 챔피언을 때린 적에게 3초간 우선 어그로를 준다.
function T.OnChampionDamage(AttackerTeam, VictimTeam)
	if T.E == nil then return end
	for _, Turret in ipairs(T.List) do
		local Target = { Team = AttackerTeam }
		if Turret.Kind == "Turret" and Turret.Team == VictimTeam and T.Alive(Turret) and InRange(Turret, Target) then
			Turret.Aggro, Turret.AggroUntil = Target, T.Clock + 3
		end
	end
end

function T.TargetingChampion(Team)
	for _, Turret in ipairs(T.List) do
		if T.Alive(Turret) and Turret.Target and not Turret.Target.Minion
			and Turret.Target.Team == Team and InRange(Turret, Turret.Target) then return Turret end
	end
	return nil
end

local function SelectTarget(Turret)
	if Turret.Aggro and T.Clock < Turret.AggroUntil and InRange(Turret, Turret.Aggro) then return Turret.Aggro end
	-- 기존 미니언 대상은 유지한다. 없으면 가장 가까운 적 미니언을 우선 공격한다.
	if Turret.Target and Turret.Target.Minion and InRange(Turret, Turret.Target) then return Turret.Target end
	local Minion = T.Minions.Nearest(Turret.Team, Turret.Location, T.Range)
	if Minion then return { Minion = Minion } end
	local Target = { Team = Other[Turret.Team] }
	return InRange(Turret, Target) and Target or nil
end

local function UpdateShots(dt)
	for Index = #T.Shots, 1, -1 do
		local Shot = T.Shots[Index]
		local At = TargetAt(Shot.Target)
		Shot.Elapsed = Shot.Elapsed + dt
		if At == nil or not T.Alive(Shot.Turret) or not Shot.Actor:IsValid() then
			Destroy(Shot.Actor)
			table.remove(T.Shots, Index)
		elseif Shot.Elapsed >= FlightTime then
			if Shot.Target.Minion then
				T.Minions.Damage(Shot.Target.Minion, Shot.Damage)
			else
				local Key = "GarenDemo." .. Shot.Target.Team .. ".PendingDamage"
				T.E.SetGameValue(Key, T.E.GetGameValue(Key, 0) + Shot.Damage)
			end
			T.FX.Flash(At, T.FX.Gold, 240, 0.2)
			Destroy(Shot.Actor)
			table.remove(T.Shots, Index)
		else
			Shot.Actor.Location = Shot.From + (At - Shot.From) * (Shot.Elapsed / FlightTime)
		end
	end
end

function T.Tick(dt)
	if T.E == nil then return end
	if T.Winner then
		for _, Shot in ipairs(T.Shots) do Destroy(Shot.Actor) end
		T.Shots = {}
		return
	end
	T.Clock = T.Clock + dt
	UpdateShots(dt)
	for _, Turret in ipairs(T.List) do
		if Turret.Kind == "Turret" and T.Alive(Turret) then
			Turret.Target = SelectTarget(Turret)
			if Turret.Target and T.Clock >= Turret.NextAttack then
				Turret.NextAttack = T.Clock + AttackInterval
				local From = FVector(Turret.Location.x,Turret.Location.y,Turret.Height*0.8)
				local Color = Turret.Team == "Blue" and T.FX.Blue or T.FX.Red
				T.Shots[#T.Shots + 1] = {
					Turret = Turret, Target = Turret.Target, From = From, Elapsed = 0,
					Damage = Turret.Target.Minion and 180 or 150,
					Actor = T.FX.Spawn("Sphere", From, nil, 0.65, Color, 1),
				}
			end
		end
	end
end

return T
