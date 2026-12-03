-- 가렌 데모: 근접/원거리/대포 미니언.
-- 양 진영에서 주기적으로 생성되어 미드 경유점을 내비메시 경로로 따라간다.
-- 사거리 안에 적 미니언이 있으면 먼저 쏘고, 없으면 적 가렌을 쏜다. 포탄이 날아가 맞으면 피해를 준다.
--
-- 모든 스크립트가 같은 표를 쓴다 (Require 결과는 공유된다).
--   플레이어 스크립트: Minions.Init(Engine) → 매 프레임 Minions.Tick(dt), EndPlay에서 Minions.Clear()
--   가렌 모듈: Minions.Nearest / Minions.Pick / Minions.Damage / Minions.ForEachEnemyInRadius 로 미니언을 찾고 때린다
-- 미니언은 씬 액터가 아니라 실행 중에 SpawnSkeletalMesh로 만든다. 엔진 함수는 Init에서 받은 플레이어 스크립트 환경으로 부른다.
-- 에셋: Content/FBX/SiegeMinion/source/SiegeMinion.fbx 를 에디터에서 Import > Skeletal Mesh로 가져와야 한다.

local M = { List = {} }

local MeshPath = "FBX/SiegeMinion/SiegeMinion.fbx.bin"
-- 팀 색: 원본 텍스처는 빨강 계열이라 Red는 그대로, Blue는 빨강·주황만 파랑으로 바꾼 텍스처를 쓴다
local TeamTextures = { Blue = "FBX/SiegeMinion/TeamColors/SiegeMinion_Blue_D.png" }
local AnimRoot = "Content/FBX/SiegeMinion/SiegeMinion_SiegeMinion_"
local K = 1.8 -- GarenDemoFX.Scale과 같은 배율

-- 미니언 진영 위치와 미드 경유점. 챔피언 우물 좌표와 별도로 관리한다.
local Layout = Require("Content/Scripts/GarenDemoLayout.lua")
local Bases = Layout.Bases
local Turrets = Require("Content/Scripts/GarenDemoTurrets.lua")
local Navigation=Require("Content/Scripts/GarenDemoMinionNavigation.lua")
local Champions = { Blue = "GarenPlayer", Red = "GarenBot" }
local Other = { Blue = "Red", Red = "Blue" }

local FirstWave, WaveInterval = 5.0, 30.0 -- 첫 웨이브와 웨이브 간격(초)
local MaxPerTeam = 16
local Types = {
	Melee={HP=477,Damage=12,Range=110*K,Interval=1.25,Gold=21,XP=60,Mesh="Content/FBX/LaneMinions/Melee.obj"},
	Ranged={HP=296,Damage=24,Range=550*K,Interval=1.5,Gold=14,XP=29,Mesh="Content/FBX/LaneMinions/Ranged.obj"},
	Siege={HP=500,Damage=40,Range=300*K,Interval=2,Gold=60,XP=93},
}
M.Types=Types
local MaxHP = 500
M.MaxHP = MaxHP -- 체력바는 플레이어 HUD 위젯(GarenDemoHUD.lua)이 그린다
local MoveSpeed = 325.0 * K          -- 롤 미니언 이속 325
local AttackRange = 300.0 * K        -- 대포 미니언 사거리 300
local AggroRange = 500.0 * K
local AttackInterval = 2.0
local AttackDamage = 40
local ShotDelay, ShotFlightTime = 0.45, 0.5
local MeshScale = 2.2                -- 블렌더 기준 높이 1.17m → 약 2.6m (가렌 약 3.6m)
local NumberLift = 260.0             -- 피해 숫자 높이 (발에서 위로)
local GroundZ = -8.0
local atan2 = math.atan

local function Flat(V)
	return FVector(V.x, V.y, 0.0)
end

local function FlatDistance(A, B)
	return Flat(A - B):Length()
end

local function YawTo(From, To)
	local D = Flat(To - From)
	return math.deg(atan2(D.y, D.x))
end

local function Anim(Name)
	return AnimRoot .. Name .. ".anim.bin"
end

---------------------------------------------------------------------------
-- 수명
---------------------------------------------------------------------------
local function DestroyMinion(Minion)
	if Minion.Actor and Minion.Actor:IsValid() then
		Minion.Actor:Destroy()
	end
end

function M.Clear()
	for _, Minion in ipairs(M.List) do
		DestroyMinion(Minion)
	end
	M.List = {}
	M.PendingSpawns={}
end

-- Engine: 플레이어 스크립트 환경에 묶인 엔진 함수 표 (GarenDemoPlayer.lua의 Engine)
function M.Init(Engine)
	M.Clear()
	M.E = Engine
	M.FX = Require("Content/Scripts/GarenDemoFX.lua")(Engine)
	M.Clock = 0.0
	M.NextWave = FirstWave
	M.Wave=0
	M.Disabled = false
	M.TintWarned = false
	M.NavigationWarned=false
	M.SpawnRetryAt=0
end

---------------------------------------------------------------------------
-- 조회 (가렌 모듈과 봇이 쓴다)
---------------------------------------------------------------------------
local function Alive(Minion)
	return not Minion.Dead and Minion.Actor ~= nil and Minion.Actor:IsValid()
end
M.Alive = Alive

function M.Location(Minion)
	return Minion.Actor.Location
end

-- Team 입장에서 적인 미니언 중 Location에서 Range 안의 가장 가까운 것
function M.Nearest(Team, Location, Range)
	local Best, BestDistance = nil, Range or math.huge
	for _, Minion in ipairs(M.List) do
		if Minion.Team ~= Team and Alive(Minion) then
			local Distance = FlatDistance(Minion.Actor.Location, Location)
			if Distance <= BestDistance then
				Best, BestDistance = Minion, Distance
			end
		end
	end
	return Best, BestDistance
end

-- 클릭한 바닥 지점 근처의 적 미니언 (우클릭 공격용)
function M.Pick(Team, Point, Radius)
	return M.Nearest(Team, Point, Radius)
end

function M.ForEachEnemyInRadius(Team, Location, Radius, Fn)
	for _, Minion in ipairs(M.List) do
		if Minion.Team ~= Team and Alive(Minion) and FlatDistance(Minion.Actor.Location, Location) <= Radius then
			Fn(Minion)
		end
	end
end

function M.Count(Team)
	local Count = 0
	for _, Minion in ipairs(M.List) do
		if Minion.Team == Team and Alive(Minion) then Count = Count + 1 end
	end
	return Count
end

---------------------------------------------------------------------------
-- 피해와 사망
---------------------------------------------------------------------------
local function Die(Minion, KillerTeam)
	Minion.Dead = true
	Minion.DeadAt = M.Clock
	Minion.Graph:SetBool("Dead", true)
	if Minion.Kind and Minion.Kind~="Siege" then
		Minion.Actor.Rotation=FRotator(0,Minion.Actor.Rotation.yaw,75)
	end
	if not M.E then return end
	local Team=Other[Minion.Team]
	local Definition=Types[Minion.Kind or "Siege"]
	local Actor=M.E.GetActorByName(Champions[Team])
	local function Add(Name,Amount)
		local Key="GarenDemo."..Team.."."..Name
		M.E.SetGameValue(Key,M.E.GetGameValue(Key,0)+Amount)
	end
	if Actor and Actor:IsValid() and M.E.GetGameValue("GarenDemo."..Team..".Alive",0)>0.5
		and FlatDistance(Actor.Location,Minion.Actor.Location)<=1600*K then Add("PendingXP",Definition.XP) end
	if KillerTeam==Team then Add("PendingGold",Definition.Gold); Add("PendingCS",1) end
end

-- 미니언에게 피해를 준다. 이펙트는 때린 쪽이 띄운다. 죽였으면 true
function M.Damage(Minion, Amount, KillerTeam)
	if not Alive(Minion) then
		return false
	end
	Minion.HP = Minion.HP - Amount
	Minion.LastHitAt = M.Clock
	if M.FX then
		local At = Minion.Actor.Location + FVector(0, 0, NumberLift)
		M.FX.FloatText(tostring(math.floor(Amount + 0.5)), At, 45 * K, 60 * K, 0.6)
	end
	if Minion.HP <= 0 then
		Minion.HP = 0
		Die(Minion, KillerTeam)
		return true
	end
	return false
end

---------------------------------------------------------------------------
-- 생성
---------------------------------------------------------------------------
local function BuildGraph(Actor)
	local G = Actor:CreateAnimGraph()
	local function Player(Name, Options)
		local Sequence = G:LoadSequence(Anim(Name))
		if not Sequence then
			error("[GarenDemo] minion animation not found: " .. Anim(Name))
		end
		return G:SequencePlayer(Sequence, Options)
	end
	local SM = G:StateMachine()
	local Idle = SM:AddState("Idle", Player("Idle", { Loop = true }))
	local Run = SM:AddState("Run", Player("Run", { Loop = true }))
	local Attack1 = SM:AddState("Attack1", Player("Attack1"), { OnEnter = { Bool = "DoAttack1", Value = false } })
	local Attack2 = SM:AddState("Attack2", Player("Attack2"), { OnEnter = { Bool = "DoAttack2", Value = false } })
	local Death = SM:AddState("Death", Player(math.random() < 0.5 and "Death" or "Death2"))
	local Moving = { Float = "Speed", Op = ">", Value = 20 }
	local Stopped = { Float = "Speed", Op = "<=", Value = 20 }
	SM:AddTransition(nil, Death, { Bool = "Dead" }, { Crossfade = 0.1, Priority = -10 })
	for _, From in ipairs({ Idle, Run, Attack1, Attack2 }) do
		if From ~= Attack1 then
			SM:AddTransition(From, Attack1, { Bool = "DoAttack1" }, { Crossfade = 0.08, Priority = 1 })
		end
		if From ~= Attack2 then
			SM:AddTransition(From, Attack2, { Bool = "DoAttack2" }, { Crossfade = 0.08, Priority = 1 })
		end
	end
	SM:AddTransition(Idle, Run, Moving, { Crossfade = 0.15, Priority = 10 })
	SM:AddTransition(Run, Idle, Stopped, { Crossfade = 0.15, Priority = 10 })
	for _, From in ipairs({ Attack1, Attack2 }) do
		SM:AddTransition(From, Idle, { Finished = true }, { Crossfade = 0.15, Priority = 10 })
		SM:AddTransition(From, Run, Moving, { Crossfade = 0.15, Priority = 11 })
	end
	SM:SetInitialState(Idle)
	G:SetRoot(SM)
	return G
end

local function SpawnMinion(Team, Kind, Index)
	Kind=Kind or "Siege"
	local Definition=Types[Kind]
	local Home, Target = Bases[Team], Bases[Other[Team]]
	local Forward = Flat(Target - Home)
	Forward = Forward / Forward:Length()
	local Side = FVector(-Forward.y, Forward.x, 0.0)
	local Slot=(Index or 1)-1
	-- 뒤쪽 미니언이 넥서스 안으로 들어가지 않도록 건물 반경 밖에서부터 배치한다.
	local Location=FVector(Home.x,Home.y,GroundZ)+Forward*(Layout.Nexuses[Team].Radius+650+math.floor(Slot/3)*220)
		+FVector(-800,800,0)+Side*((Slot%3-1)*180)
	local FirstGoal=Layout.MidLane[Team=="Blue" and 1 or #Layout.MidLane]
	local NavStatus,SpawnPath=Navigation.Find(Location,FirstGoal)
	if NavStatus=="Success" and SpawnPath and #SpawnPath>1
		and FlatDistance(SpawnPath[1],Location)<=220 and FlatDistance(SpawnPath[#SpawnPath],FirstGoal)<=220 then
		Location=SpawnPath[1]
	else
		if not M.NavigationWarned then
			M.NavigationWarned=true
			print("[GarenDemo] 미니언 출발 경로를 확인할 수 없습니다: "..NavStatus..". 유효한 경로가 생길 때까지 생성을 보류합니다.")
		end
		return false
	end
	local Yaw = math.deg(atan2(Forward.y, Forward.x))

	local Ok, Actor
	if Kind=="Siege" then Ok,Actor=pcall(M.E.SpawnSkeletalMesh,MeshPath,Location,FRotator(0,Yaw,0))
	else Ok,Actor=pcall(M.E.SpawnMesh,Definition.Mesh,Location,FRotator(0,Yaw,0),FVector(1,1,1)) end
	if not Ok or Actor == nil then
		-- 에셋이 아직 없으면 한 번만 알리고 미니언을 끈다
		print("[GarenDemo] 대포 미니언 에셋이 없습니다. Content/FBX/SiegeMinion/source/SiegeMinion.fbx 를 "
			.. "Content Drawer > Import > Skeletal Mesh로 가져오세요. (" .. tostring(Actor) .. ")")
		M.Disabled = true
		return
	end
	Actor.Scale = Kind=="Siege" and FVector(MeshScale, MeshScale, MeshScale) or FVector(1,1,1)
	Actor:SetCollisionEnabled("NoCollision")
	if Kind~="Siege" then
		local R,G,B=0.9,0.28,0.2
		if Team=="Blue" then R,G,B=0.2,0.5,0.95 end
		Actor:SetMaterialTint(R,G,B)
	elseif TeamTextures[Team] then
		local TintOk, TintError = pcall(Actor.SetMaterialTint, Actor, 1.0, 1.0, 1.0, TeamTextures[Team])
		if not TintOk and not M.TintWarned then
			M.TintWarned = true
			print("[GarenDemo] 미니언 팀 색을 바꾸지 못했습니다: " .. tostring(TintError))
		end
	end
	local GraphOk, Graph=true,nil
	if Kind=="Siege" then GraphOk,Graph=pcall(BuildGraph,Actor)
	else
		Graph={SetFloat=function(Self,Name,Value) Self[Name]=Value end,
			SetBool=function(Self,Name,Value) Self[Name]=Value; if Name=="DoAttack1" or Name=="DoAttack2" then Self.AttackAt=M.Clock end end}
	end
	if not GraphOk then
		print("[GarenDemo] 대포 미니언 애니메이션을 만들지 못했습니다: " .. tostring(Graph))
		Actor:Destroy()
		M.Disabled = true
		return
	end
	local Route = {}
	for Index = 1, #Layout.MidLane do
		Route[#Route + 1] = Layout.MidLane[Team == "Blue" and Index or (#Layout.MidLane + 1 - Index)]
	end
	Route[#Route + 1] = Layout.LaneEnds[Other[Team]]
	M.List[#M.List + 1] = {
		Team = Team,
		Kind=Kind, MaxHP=Definition.HP, AttackDamage=Definition.Damage, AttackRange=Definition.Range, AttackInterval=Definition.Interval,
		CrowdRadius=Kind=="Siege" and 90 or 65,
		Actor = Actor,
		Graph = Graph,
		HP = Definition.HP,
		Goal = Route[1], Route = Route, RouteIndex = 1,
		NavGroundZ=Location.z,
		Forward = Forward,
		NextAttack = M.Clock + 0.5,
	}
	M.FX.GroundRing(Location, Team == "Blue" and M.FX.Blue or M.FX.Red, 100 * K, 300 * K, 0.4, 1.0)
	return true
end

---------------------------------------------------------------------------
-- 공격
---------------------------------------------------------------------------
-- 미니언이 노리는 대상: { Kind = "Minion", Minion = ... } 또는 { Kind = "Champion", Actor = ... }
local function ChampionTarget(Team, Location, Range)
	local Enemy = Other[Team]
	if M.E.GetGameValue("GarenDemo." .. Enemy .. ".Alive", 1) < 0.5 then
		return nil
	end
	local Actor = M.E.GetActorByName(Champions[Enemy])
	if Actor and Actor:IsValid() and FlatDistance(Actor.Location, Location) <= Range then
		return Actor
	end
	return nil
end

local function FindTarget(Minion)
	local Location = Minion.Actor.Location
	local Enemy = M.Nearest(Minion.Team, Location, AggroRange)
	if Enemy then
		return { Kind = "Minion", Minion = Enemy }
	end
	local Champion = ChampionTarget(Minion.Team, Location, AggroRange)
	if Champion then
		return { Kind = "Champion", Actor = Champion }
	end
	local Turret = Turrets.Nearest(Minion.Team, Location, AggroRange + Turrets.MaxRadius)
	if Turret then return { Kind = "Turret", Turret = Turret } end
	return nil
end

local function TargetLocation(Target)
	if Target.Kind == "Turret" then
		return Turrets.Alive(Target.Turret) and Target.Turret.Location or nil
	end
	if Target.Kind == "Minion" then
		return Alive(Target.Minion) and Target.Minion.Actor.Location or nil
	end
	if not Target.Actor:IsValid() then
		return nil
	end
	local Team = Target.Actor.Name == Champions.Blue and "Blue" or "Red"
	if M.E.GetGameValue("GarenDemo." .. Team .. ".Alive", 1) < 0.5 then
		return nil
	end
	-- 가렌 위치는 캡슐 중심이라 발로 내린다
	return Target.Actor.Location - FVector(0, 0, 225.0)
end

local function HitTarget(Minion, Target)
	if Turrets.Winner then return end
	if Target.Kind == "Turret" then
		Turrets.Damage(Target.Turret, Minion.AttackDamage or AttackDamage)
		return
	end
	if Target.Kind == "Minion" then
		M.Damage(Target.Minion, Minion.AttackDamage or AttackDamage)
		return
	end
	local Team = Target.Actor.Name == Champions.Blue and "Blue" or "Red"
	local Key = "GarenDemo." .. Team .. ".PendingDamage"
	M.E.SetGameValue(Key, M.E.GetGameValue(Key, 0) + (Minion.AttackDamage or AttackDamage))
end

-- 포탄: 대포 입구에서 대상까지 포물선으로 날아간다
local function FireShot(Minion, Target)
	if Minion.Kind=="Melee" then
		local At=TargetLocation(Target)
		if At and FlatDistance(At,Minion.Actor.Location)<=(Minion.AttackRange or AttackRange)+(Target.Kind=="Turret" and Turrets.SurfaceRadius(Target.Turret,Minion.Actor.Location) or 0)+100 then
			HitTarget(Minion,Target)
			M.FX.Slash(Minion.Actor.Location+FVector(0,0,120),Minion.Actor.Rotation.yaw,220,M.FX.White,0.2,false)
		end
		return
	end
	local FX = M.FX
	local From = Minion.Actor.Location + Minion.Forward * (120.0 * MeshScale / 2.2) + FVector(0, 0, 130.0)
	local Ball = FX.Spawn("Sphere", From, nil, 0.18, { 1.4, 0.8, 0.3 }, 0.9)
	FX.Flash(From, { 1.6, 0.9, 0.4 }, 120 * K, 0.2)
	M.E.StartCoroutine(function()
		local Elapsed = 0.0
		local Step = 1.0 / 60.0
		while Elapsed < ShotFlightTime do
			wait(Step)
			Elapsed = Elapsed + Step
			local To = TargetLocation(Target)
			if To == nil or not Ball:IsValid() then
				break
			end
			local T = math.min(1.0, Elapsed / ShotFlightTime)
			local Aim = To + FVector(0, 0, 120.0)
			local Arc = 4.0 * T * (1.0 - T) * 220.0
			Ball.Location = From + (Aim - From) * T + FVector(0, 0, Arc)
		end
		local To = TargetLocation(Target)
		if Ball:IsValid() then
			Ball:Destroy()
		end
		if To ~= nil and Alive(Minion) then
			HitTarget(Minion, Target)
			FX.Flash(To + FVector(0, 0, 120.0), { 1.7, 0.7, 0.25 }, 170 * K, 0.25)
			FX.GroundRing(To, { 1.5, 0.6, 0.2 }, 60 * K, 200 * K, 0.3, 0.8)
		end
	end)
end

---------------------------------------------------------------------------
-- 갱신
---------------------------------------------------------------------------
local function UpdateMinion(Minion, DeltaTime)
	local Actor = Minion.Actor
	local Location = Actor.Location

	-- 대상: 0.3초마다 다시 고른다 (적 미니언 우선)
	if Minion.Target == nil or TargetLocation(Minion.Target) == nil or M.Clock >= (Minion.Retarget or 0) then
		Minion.Target = FindTarget(Minion)
		Minion.Retarget = M.Clock + 0.3
	end

	local Speed = 0.0
	local TargetAt = Minion.Target and TargetLocation(Minion.Target)
	local Range = (Minion.AttackRange or AttackRange) + (Minion.Target and Minion.Target.Kind == "Turret" and Turrets.SurfaceRadius(Minion.Target.Turret,Location) or 0)
	local CanAttack=TargetAt~=nil and FlatDistance(TargetAt, Location)<=Range
	if CanAttack then
		local Hit=M.E.LineTrace(Location+FVector(0,0,130),TargetAt+FVector(0,0,130),"Visibility",Actor)
		local TargetRadius=Minion.Target.Kind=="Turret" and (Hit and Turrets.SurfaceRadius(Minion.Target.Turret,Hit.ImpactPoint) or Minion.Target.Turret.Radius)+80 or 100
		CanAttack=Hit==nil or FlatDistance(Hit.ImpactPoint,TargetAt)<=TargetRadius
	end
	if CanAttack then
		Navigation.Stop(Minion)
		-- 사거리 안: 멈춰서 쏜다
		Actor.Rotation = FRotator(0, YawTo(Location, TargetAt), 0)
		if M.Clock >= Minion.NextAttack then
			Minion.NextAttack = M.Clock + (Minion.AttackInterval or AttackInterval)
			Minion.AttackFlip = not Minion.AttackFlip
			Minion.Graph:SetBool(Minion.AttackFlip and "DoAttack1" or "DoAttack2", true)
			local Target = Minion.Target
			M.E.StartCoroutine(function()
				wait(ShotDelay)
				if Alive(Minion) then
					FireShot(Minion, Target)
				end
			end)
		end
	else
		-- 대상 쪽(없으면 라인을 따라 적 진영)으로 걷는다
		local Goal = TargetAt or Minion.Goal
		if TargetAt and Minion.Target.Kind=="Turret" then
			local Away=Flat(Location-TargetAt)
			if Away:Length()>1 then
				Goal=TargetAt+Away/Away:Length()*(Turrets.SurfaceRadius(Minion.Target.Turret,Location)+(Minion.AttackRange or AttackRange)*0.65)
			end
		end
		local ToGoal = Flat(Goal - Location)
		local Distance = ToGoal:Length()
		local AtNavGoal=Minion.NavReached and Minion.NavGoal and FlatDistance(Minion.NavGoal,Goal)<160
		if TargetAt == nil and Minion.Route and Minion.RouteIndex < #Minion.Route and (Distance < 200 or AtNavGoal) then
			Navigation.Stop(Minion)
			Minion.RouteIndex = Minion.RouteIndex + 1
			Minion.Goal = Minion.Route[Minion.RouteIndex]
			Minion.Graph:SetFloat("Speed", 0)
			return
		end
		if TargetAt == nil and (not Minion.Route or Minion.RouteIndex >= #Minion.Route) and Distance < 500.0 * K then
			-- 적 진영에 닿으면 터지며 사라진다
			M.FX.Flash(Location + FVector(0, 0, 150.0), { 1.6, 0.8, 0.3 }, 300 * K, 0.3)
			Die(Minion)
			return
		end
		-- 앞 개체와 간격을 유지하고, 우회할 때도 검증된 내비 경로로만 이동한다.
		if Distance>1 then Speed=Navigation.Move(Minion,Goal,DeltaTime,M.Clock,MoveSpeed,M.List) end
	end
	Minion.Graph:SetFloat("Speed", Speed)
	if Minion.Kind and Minion.Kind~="Siege" then
		local Bob=Speed>0 and math.abs(math.sin(M.Clock*9))*12 or math.sin(M.Clock*2)*2
		Actor.Location=FVector(Actor.Location.x,Actor.Location.y,(Minion.NavGroundZ or GroundZ)+Bob)
		local AttackAt=Minion.Graph.AttackAt or -10
		if M.Clock-AttackAt<0.5 then Actor.Rotation=FRotator(0,Actor.Rotation.yaw,math.sin((M.Clock-AttackAt)*math.pi*2)*20) end
	end
end

function M.Tick(DeltaTime)
	if M.E == nil then
		return
	end
	if Turrets.Winner then
		for _, Minion in ipairs(M.List) do
			if Alive(Minion) then Minion.Graph:SetFloat("Speed", 0) end
		end
		return
	end
	M.Clock = (M.Clock or 0.0) + DeltaTime

	if not M.Disabled and M.Clock >= M.NextWave and #M.PendingSpawns==0 then
		M.NextWave = M.Clock + WaveInterval
		M.Wave=M.Wave+1
		for _, Team in ipairs({ "Blue", "Red" }) do
			local Wave={"Melee","Melee","Melee","Ranged","Ranged","Ranged"}
			if M.Wave%3==0 then Wave[#Wave+1]="Siege" end
			for Index,Kind in ipairs(Wave) do
				M.PendingSpawns[#M.PendingSpawns+1]={Team=Team,Kind=Kind,Index=Index}
			end
		end
	end

	if not M.Disabled and #M.PendingSpawns>0 and M.Clock>=M.SpawnRetryAt then
		M.SpawnRetryAt=M.Clock+0.6
		local Pending={}
		for _,Spawn in ipairs(M.PendingSpawns) do
			if not M.Disabled and M.Count(Spawn.Team)<MaxPerTeam and not SpawnMinion(Spawn.Team,Spawn.Kind,Spawn.Index) and not M.Disabled then
				Pending[#Pending+1]=Spawn
			end
		end
		M.PendingSpawns=Pending
	end

	local Keep = {}
	for _, Minion in ipairs(M.List) do
		if Minion.Dead then
			-- 쓰러진 뒤 2.5초 동안 사망 모션을 보여 주고 지운다
			if M.Clock - (Minion.DeadAt or 0) < 2.5 then
				Keep[#Keep + 1] = Minion
			else
				DestroyMinion(Minion)
			end
		elseif Minion.Actor and Minion.Actor:IsValid() then
			UpdateMinion(Minion, DeltaTime)
			Keep[#Keep + 1] = Minion
		end
	end
	M.List = Keep
end

return M
