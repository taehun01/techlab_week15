-- 가렌 데모: 가렌 한 명의 상태와 전투. 플레이어 가렌(GarenDemoPlayer.lua)과 봇 가렌(GarenDemoBot.lua)이 같이 쓴다.
-- 조작(입력/AI)은 부르는 스크립트가 하고, 이 모듈은 이동·스킬·체력·사망/부활·이펙트를 맡는다.
--
-- 사용법:
--   local C = Require("Content/Scripts/GarenDemoChampion.lua")(Engine, obj, script_state, Config)
--   Engine : 액터 스크립트 환경에 묶인 엔진 함수 테이블. 엔진은 "부른 함수의 환경"으로 주인 액터를 찾으므로
--            모듈 안에서 SpawnMesh 등을 직접 부르면 안 되고, 각 액터 스크립트가 감싼 함수를 넘겨야 한다.
--   Config : { Team = "Blue"|"Red", Enemy = 상대 액터 이름, Title = 머리 위 이름,
--              Controlled = true면 플레이어 컨트롤러 길찾기(MoveToLocation), 아니면 FindNavPath로 직접 따라간다 }
--
-- 두 가렌은 GameValue로 통신한다 (<Team>은 Blue/Red):
--   GarenDemo.<Team>.HP / MaxHP / Alive / Spinning   매 프레임 자기 상태를 올린다
--   GarenDemo.<Team>.PendingDamage / PendingBig      상대가 넣은 피해. 받는 쪽이 매 프레임 꺼내 체력에 반영한다
--   GarenDemo.<Team>.Kills / Deaths                  전적

return function(E, obj, S, Config)
local FX = Require("Content/Scripts/GarenDemoFX.lua")(E)
-- 대포 미니언 관리자 (모든 스크립트가 같은 표를 쓴다)
local Minions = Require("Content/Scripts/GarenDemoMinions.lua")
local Turrets = Require("Content/Scripts/GarenDemoTurrets.lua")
local Layout = Require("Content/Scripts/GarenDemoLayout.lua")
local Balance = Require("Content/Scripts/GarenDemoBalance.lua")
local Progress = Require("Content/Scripts/GarenDemoProgression.lua")(S)
local Vision = Require("Content/Scripts/GarenDemoVision.lua")
local Floating=Require("Content/Scripts/GarenDemoFloatingText.lua")
local K = FX.Scale -- 거리와 속도 배율 (롤 수치 x K = 이 맵의 cm)

local C = {}
local Team = Config.Team
local EnemyTeam = (Team == "Blue") and "Red" or "Blue"
local AnimRoot = "Content/FBX/Garen/Garen_Garen_"

---------------------------------------------------------------------------
-- 수치
---------------------------------------------------------------------------
local MaxHP = 690
local MoveSpeed = 340.0 * K      -- 롤 가렌 기본 이속 340
local AttackRange = 200.0 * K    -- 캡슐 중심 간 거리 기준
local AttackInterval = 1 / 0.625
local AttackHitDelay = 0.35      -- 평타 시작 후 피해가 들어가는 시점
local AttackDamage = 66
local QBonusDamage = 30
local QWindow = 4.5
local QSpeedBonus = 0.35         -- 결정타 이속 +35%
local QSpeedDuration = 2.5
local QCooldown, WCooldown, ECooldown, RCooldown = 8, 22, 9, 120
local WDuration, WReduction = 2.5, 0.3 -- 용기: 받는 피해 30% 감소
local EDuration, ETickInterval, ERadius, ETickDamage = 3.0, 0.3, 325.0 * K, 14
local RRange, RBaseDamage, RMissingRatio = 400.0 * K, 150, 0.35
local RHitDelay = 0.55
local IgniteRange, IgniteCooldown = 600.0 * K, 180.0 -- 점화: 5초 동안 고정 피해
local IgniteTicks, IgniteTickDamage = 5, 35
local FlashRange, FlashCooldown = 400.0 * K, 300.0
local FlashRadius = 45.0 * K     -- 데모 캡슐 반지름
local RespawnDelay = 6.0
local RecallDuration = 8.0       -- 귀환(B): 8초 동안 가만히 있으면 진영으로 돌아간다
local RecallFinishTime = 33 / 24 -- 마지막 이만큼(recall_leadout 길이)은 칼을 머리 위로 드는 마무리 모션
local HasteBonus, HasteDuration = 0.5, 8.0 -- 귀환/부활 직후 진영 이속(롤 홈가드). 맞거나 공격하면 끊긴다
local FountainRadius = 900.0 * K -- 진영 안에서는 체력이 빠르게 찬다
local FountainRegen = 0.2        -- 초당 최대 체력 비율
local ChestHeight = 130.0 * K    -- 발바닥 기준 가슴 높이
local HeadHeight = 270.0 * K
-- 이동 목표를 내비메시에 붙이는 범위(cm). 벽이나 장애물 위를 찍어도 이 범위 안의 가장 가까운 곳까지 간다.
local GoalExtentH, GoalExtentV = 1000.0, 200.0

-- 시작/귀환/부활/회복은 넥서스가 아닌 뒤쪽 우물을 공유한다.
-- 위치 조정은 GarenDemoLayout.lua에서 한다 (Z는 내비메시 높이를 쓴다).
local Bases = Layout.Fountains

C.Stats = {
	Scale = K, RecallDuration = RecallDuration, MaxHP = MaxHP, AttackRange = AttackRange, ERadius = ERadius, RRange = RRange,
	IgniteRange = IgniteRange, FlashRange = FlashRange, MoveSpeed = MoveSpeed,
	Cooldowns = { Q = QCooldown, W = WCooldown, E = ECooldown, R = RCooldown, D = IgniteCooldown, F = FlashCooldown },
}

local atan2 = math.atan
local ReadyKeys = { Q = "QReadyAt", W = "WReadyAt", E = "EReadyAt", R = "RReadyAt", D = "DReadyAt", F = "FlashReadyAt" }

local function Key(T, Name)
	return "GarenDemo." .. T .. "." .. Name
end

local function Anim(Name)
	return AnimRoot .. Name .. "_anm.anim.bin"
end

local function Flat(V)
	return FVector(V.x, V.y, 0.0)
end

local function FlatDistance(A, B)
	return Flat(A - B):Length()
end

local function HalfHeight()
	return S.HalfHeight or (125.0 * K)
end

-- 캡슐 중심이 아니라 발바닥 위치 (이펙트 기준점). 두 가렌의 캡슐이 같아서 상대에게도 쓴다.
local function Feet(Actor)
	return Actor.Location - FVector(0, 0, HalfHeight())
end

local function YawTo(From, To)
	local D = Flat(To - From)
	return math.deg(atan2(D.y, D.x))
end

local function FaceTowards(Target)
	if FlatDistance(Target, obj.Location) < 1.0 then
		return
	end
	obj.Rotation = FRotator(0.0, YawTo(obj.Location, Target), 0.0)
end

local function Now()
	return S.Clock or 0.0
end

local function Notice(Text)
	FX.FloatText(Text, Feet(obj) + FVector(0, 0, HeadHeight + 40 * K), 50 * K, 50 * K, 0.9)
end

-- 쿨타임 메시지는 플레이어에게만 띄운다 (봇이 띄우면 화면이 지저분하다)
local function CooldownNotice(Label, ReadyAt)
	if Config.Controlled then
		Floating.Announce("아직 준비되지 않았습니다.",1.2)
	end
end

---------------------------------------------------------------------------
-- 상대
---------------------------------------------------------------------------
function C.Enemy()
	local Actor = E.GetActorByName(Config.Enemy)
	if Actor and Actor:IsValid() then
		return Actor
	end
	return nil
end

function C.EnemyAlive()
	return E.GetGameValue(Key(EnemyTeam, "Alive"), 1) > 0.5
end

function C.EnemyHP()
	return E.GetGameValue(Key(EnemyTeam, "HP"), MaxHP)
end

function C.EnemyMaxHP()
	return math.max(1, E.GetGameValue(Key(EnemyTeam, "MaxHP"), MaxHP))
end

function C.EnemySpinning()
	return E.GetGameValue(Key(EnemyTeam, "Spinning"), 0) > 0.5
end

-- 살아 있는 상대 (없으면 nil)
local function LiveEnemy()
	local Target = C.Enemy()
	if Target ~= nil and C.EnemyAlive() and Vision.Visible(Team,Target.Location) then
		return Target
	end
	return nil
end

function C.DistanceToEnemy()
	local Target = C.Enemy()
	if Target == nil then
		return math.huge
	end
	return FlatDistance(Target.Location, obj.Location)
end

local function DealDamage(Amount, bBig)
	if Turrets.Winner then return end
	S.HasteUntil = nil
	Turrets.OnChampionDamage(Team, EnemyTeam)
	local Pending = Key(EnemyTeam, "PendingDamage")
	E.SetGameValue(Pending, E.GetGameValue(Pending, 0) + Amount)
	E.SetGameValue(Key(EnemyTeam, "PendingChampionHit"), 1)
	if bBig then
		E.SetGameValue(Key(EnemyTeam, "PendingBig"), 1)
	end
end

local function DealTrueDamage(Amount)
	if Turrets.Winner then return end
	Turrets.OnChampionDamage(Team, EnemyTeam)
	local Pending=Key(EnemyTeam,"PendingTrueDamage")
	E.SetGameValue(Pending,E.GetGameValue(Pending,0)+Amount)
	E.SetGameValue(Key(EnemyTeam,"PendingChampionHit"),1)
end

local function RefreshStats()
	local Bonus=Progress.Bonus()
	local Growth=(S.Level-1)*(0.7025+0.0175*(S.Level-1))
	MaxHP=math.floor(690+98*Growth+Bonus.Health)
	MoveSpeed=(340+Bonus.Move)*K
	AttackDamage=66+4.5*Growth+Bonus.Attack
	AttackInterval=1/(0.625*(1+0.0365*Growth))
	C.Stats.MaxHP,C.Stats.MoveSpeed,C.Stats.AttackDamage=MaxHP,MoveSpeed,AttackDamage
	C.Stats.Armor=38+4.2*Growth+Bonus.Armor+(S.Ranks.W>0 and (S.CourageStacks or 0)*0.2 or 0)
	C.Stats.AttackSpeedBonus=0.0365*Growth
	C.Stats.Level=S.Level
	C.Stats.BonusHP=Bonus.Health+98*Growth
	C.Stats.ItemRegen=Bonus.Regen
	C.Stats.MinionDamage=Bonus.MinionDamage
	C.Stats.HitRegenMax=Bonus.HitRegenMax
	for Name,Values in pairs(Balance.Cooldowns) do
		C.Stats.Cooldowns[Name]=Values[math.max(1,(S.Ranks or {})[Name] or 1)]
	end
	local Ranks=S.Ranks
	QBonusDamage=Balance.QDamage[math.max(1,Ranks.Q)]+AttackDamage*0.5
	QSpeedDuration=Balance.QSpeedDuration[math.max(1,Ranks.Q)]
	WDuration=Balance.WDuration[math.max(1,Ranks.W)]
	RBaseDamage=Balance.RDamage[math.max(1,Ranks.R)]
	RMissingRatio=Balance.RMissing[math.max(1,Ranks.R)]
	IgniteTickDamage=(50+20*S.Level)/5
end

function C.Level() return S.Level or 1 end
function C.Gold() return S.Gold or 0 end
function C.XP() return S.XP or 0 end
function C.XPRequired() return Progress.RequiredXP() end
function C.SkillPoints() return S.SkillPoints or 0 end
function C.Rank(Name) return (S.Ranks or {})[Name] or 0 end
function C.CanLearn(Name) return Progress.CanLearn(Name) end
function C.Learn(Name)
	if Turrets.Winner or not Progress.Learn(Name) then return false end
	RefreshStats()
	return true
end
function C.Inventory() return S.Inventory end
function C.PurchaseStatus(Index) return Progress.CanBuy(Index,C.InFountain(),not S.Dead and not Turrets.Winner) end
function C.PotionIn() return math.max(0,(S.PotionUntil or 0)-Now()) end
function C.UseItem(Slot)
	local Ok,Item=Progress.Consume(Slot,not S.Dead and not Turrets.Winner,S.HP>=MaxHP,C.PotionIn()>0)
	if not Ok then if Config.Controlled then Notice(Item) end; return false end
	S.PotionUntil=Now()+Item.Duration
	S.PotionRate=Item.Heal/Item.Duration
	if Config.Controlled then Notice("체력 물약 사용") end
	return true
end
function C.Buy(Index)
	local OldMax=MaxHP
	local Ok,Message=Progress.Buy(Index,C.InFountain(),not S.Dead and not Turrets.Winner)
	if Ok then RefreshStats(); S.HP=math.min(MaxHP,S.HP+MaxHP-OldMax) end
	if Config.Controlled then Notice(Message) end
	return Ok
end
function C.Sell(Slot)
	local Ok,Message=Progress.Sell(Slot,C.InFountain(),not S.Dead and not Turrets.Winner)
	if Ok then RefreshStats(); S.HP=math.min(S.HP,MaxHP) end
	if Config.Controlled then Notice(Message) end
	return Ok
end
function C.VisibleEnemy()
	local Enemy=C.Enemy()
	return Enemy~=nil and C.EnemyAlive() and Vision.Visible(Team,Enemy.Location)
end
function C.CanCast(Name)
	return not S.Dead and not Turrets.Winner and (S.Ranks[Name]==nil or S.Ranks[Name]>0)
		and (Name=="D" or Name=="F" or Now()>=E.GetGameValue(Key(Team,"SilencedUntil"),0))
end

-- 타격 정지만 적용한다. 화면 흔들림은 사용하지 않는다.
local function Impact(Shake, StopTime, Dilation)
	if StopTime then
		E.StartHitStop(StopTime, Dilation)
	end
end

---------------------------------------------------------------------------
-- 자기 상태
---------------------------------------------------------------------------
function C.Now() return Now() end
function C.IsDead() return S.Dead == true end
function C.HP() return S.HP or MaxHP end
function C.IsSpinning() return S.Spinning == true end
function C.QEmpowered() return S.QReadyUntil ~= nil and Now() <= S.QReadyUntil end
function C.WActive() return S.WUntil ~= nil and Now() < S.WUntil end
function C.LastDamagedAt() return S.LastDamagedAt or -100.0 end
function C.HomeLocation() return S.Home end
function C.Feet(Actor) return Feet(Actor or obj) end
function C.IsAttacking() return S.AttackTarget == true end
function C.AttackWindupIn() return math.max(0,(S.AttackWindupUntil or 0)-Now()) end
function C.AttackReadyIn() return math.max(0,(S.NextAttackTime or 0)-Now()) end
function C.RespawnIn() return S.Dead and math.max(0, (S.RespawnAt or 0) - Now()) or 0 end
function C.IsRecalling() return S.RecallEnd ~= nil end
function C.HasHaste() return S.HasteUntil ~= nil and Now() < S.HasteUntil end
function C.RecallIn() return S.RecallEnd and math.max(0, S.RecallEnd - Now()) or 0 end

-- 남은 쿨타임 (0이면 사용 가능). Key: Q, W, E, R, D, F
function C.Cooldown(Name)
	return math.max(0, (S[ReadyKeys[Name]] or 0) - Now())
end

function C.Ready(Name)
	return C.CanCast(Name) and C.Cooldown(Name) <= 0
end

function C.InFountain()
	return S.Home ~= nil and FlatDistance(obj.Location, S.Home) <= FountainRadius
end

-- 지금 R을 쓰면 들어갈 피해 (봇이 처형 판단에 쓴다)
function C.RDamage()
	return math.floor(RBaseDamage + (C.EnemyMaxHP() - C.EnemyHP()) * RMissingRatio)
end

local function Publish()
	E.SetGameValue(Key(Team, "HP"), S.HP)
	E.SetGameValue(Key(Team, "MaxHP"), MaxHP)
	E.SetGameValue(Key(Team, "Alive"), S.Dead and 0 or 1)
	E.SetGameValue(Key(Team, "Spinning"), S.Spinning and 1 or 0)
	E.SetGameValue(Key(Team, "Level"), S.Level or 1)
	E.SetGameValue(Key(Team, "Armor"), C.Stats.Armor or 38)
	-- 판정에 필요한 공개 전투 상태. 봇은 시야에 보이는 동안에만 관측한다.
	E.SetGameValue(Key(Team,"AttackDamage"),AttackDamage)
	E.SetGameValue(Key(Team,"MoveSpeed"),S.CurrentMoveSpeed or MoveSpeed)
	E.SetGameValue(Key(Team,"WActive"),C.WActive() and 1 or 0)
	E.SetGameValue(Key(Team,"QEmpowered"),C.QEmpowered() and 1 or 0)
	E.SetGameValue(Key(Team,"Shield"),Now()<(S.ShieldUntil or 0) and (S.ShieldHP or 0) or 0)
	E.SetGameValue(Key(Team,"RWindup"),Now()<(S.RCastingUntil or 0) and 1 or 0)
end


---------------------------------------------------------------------------
-- 애니메이션 그래프
---------------------------------------------------------------------------
local function BuildAnimGraph()
	local G = obj:CreateAnimGraph()
	local function Seq(Name)
		local Sequence = G:LoadSequence(Anim(Name))
		if not Sequence then
			error("[GarenDemo] animation not found: " .. Anim(Name))
		end
		return Sequence
	end
	local function Player(Name, Options)
		return G:SequencePlayer(Seq(Name), Options)
	end

	-- E 회전: 몸이 보는 방향 대비 이동 방향(SpinAngle, -180~180도)에 맞춰 다리 모션을 섞는다
	local SpinSpace = G:CreateBlendSpace()
	for _, Angle in ipairs({ -180, -90, 0, 90, 180 }) do
		SpinSpace:AddSample(Seq("garen_base_spell3_" .. Angle), Angle)
	end

	local SM = G:StateMachine()
	local function Trigger(Name)
		return { OnEnter = { Bool = Name, Value = false } } -- 상태에 들어가며 트리거를 끈다
	end
	-- 대기/이동
	local IdleLeadIn = SM:AddState("IdleLeadIn", Player("garen_2013_idle_leadin"))
	local Idle = SM:AddState("Idle", Player("garen_2013_idle1", { Loop = true }))
	local Idle2 = SM:AddState("Idle2", Player("garen_2013_idle2"), Trigger("Idle2"))
	local Idle3 = SM:AddState("Idle3", Player("garen_2013_idle3"), Trigger("Idle3"))
	local Run = SM:AddState("Run", Player("garen_2013_run", { Loop = true }))
	local RunQ = SM:AddState("RunQ", Player("garen_2013_run_spell1", { Loop = true }))
	local RunHaste = SM:AddState("RunHaste", Player("garen_2013_run_haste", { Loop = true }))
	-- 전투
	local Atk1 = SM:AddState("Attack1", Player("garen_2013_attack_01", { PlayRate = 2.0 }), Trigger("DoAttack1"))
	local Atk2 = SM:AddState("Attack2", Player("garen_2013_attack_02", { PlayRate = 2.0 }), Trigger("DoAttack2"))
	local Q = SM:AddState("Q", Player("garen_2013_spell1", { PlayRate = 1.0 }), Trigger("DoQ"))
	local E3 = SM:AddState("E", G:BlendSpacePlayer(SpinSpace, "SpinAngle", { PlayRate = 1.3 }))
	local R = SM:AddState("R", Player("garen_2013_spell4", { PlayRate = 1.0 }), Trigger("DoR"))
	-- 사망/부활/귀환
	local Death = SM:AddState("Death", Player("garen_2013_death"))
	local Respawn = SM:AddState("Respawn", Player("garen_2013_respawn"), Trigger("Respawn"))
	local RecallIn = SM:AddState("RecallIn", Player("garen_2013_recall"))
	local RecallLoop = SM:AddState("RecallLoop", Player("garen_2013_recall_loop", { Loop = true }))
	local RecallFinish = SM:AddState("RecallFinish", Player("garen_2013_recall_leadout"), Trigger("RecallFinish"))
	-- 감정표현
	local DanceIn = SM:AddState("DanceIn", Player("garen_2013_dance"))
	local Dance = SM:AddState("Dance", Player("garen_2013_dance_loop", { Loop = true }))
	local JokeIn = SM:AddState("JokeIn", Player("garen_2013_joke"), Trigger("DoJoke"))
	local JokeLoop = SM:AddState("JokeLoop", Player("garen_2013_joke_loop", { Loop = true }))
	local Taunt = SM:AddState("Taunt", Player("garen_2013_taunt"), Trigger("DoTaunt"))
	local Laugh = SM:AddState("Laugh", Player("garen_2013_laugh"), Trigger("DoLaugh"))

	local Moving = { Float = "Speed", Op = ">", Value = 30 }
	local Stopped = { Float = "Speed", Op = "<=", Value = 30 }

	local function Join(...)
		local Out = {}
		for _, List in ipairs({ ... }) do
			for _, State in ipairs(List) do
				Out[#Out + 1] = State
			end
		end
		return Out
	end
	local function From(List, To, Rule, Crossfade, Priority)
		for _, State in ipairs(List) do
			if State ~= To then
				SM:AddTransition(State, To, Rule, { Crossfade = Crossfade, Priority = Priority })
			end
		end
	end

	-- 상태 묶음
	local Emotes = { DanceIn, Dance, JokeIn, JokeLoop, Taunt, Laugh }
	local Calm = Join({ IdleLeadIn, Idle, Idle2, Idle3 }, Emotes) -- 서 있는 상태
	local Moves = { Run, RunQ, RunHaste }
	local Actions = { Atk1, Atk2, Q }
	local Interruptible = Join(Calm, Moves, Actions) -- 스킬/평타가 끊고 들어갈 수 있는 상태

	-- 엔진은 Priority 값이 "작은" 전환부터 검사한다.
	--   -10 사망 / 0~2 스킬·평타 / 3~5 귀환·감정표현 / 9 이상 이동·종료
	local SkillCut, AttackCut = 0.03, 0.05

	-- 사망과 부활 (From이 nil이면 Any State)
	SM:AddTransition(nil, Death, { Bool = "Dead" }, { Crossfade = 0.1, Priority = -10 })
	SM:AddTransition(Death, Respawn, { Bool = "Respawn" }, { Crossfade = 0.1 })
	SM:AddTransition(Respawn, Idle, { Finished = true }, { Crossfade = 0.2, Priority = 10 })
	SM:AddTransition(Respawn, Run, Moving, { Crossfade = 0.15, Priority = 11 })

	-- 스킬/평타: 이동·대기·감정표현·이전 평타 모션 중에도 바로 끊고 들어간다
	From(Join(Interruptible, { E3 }), R, { Bool = "DoR" }, SkillCut, 0) -- R은 E 회전도 끊는다
	From(Interruptible, E3, { Bool = "Spinning" }, SkillCut, 1)
	-- 귀환 마무리/부활 모션 중에도 유효한 공격 명령이 바로 진입한다.
	-- 사망은 우선순위 -10으로 우선하며 스킬/사망 시작 시 공격 트리거를 비운다.
	SM:AddTransition(nil, Q, { Bool = "DoQ" }, { Crossfade=SkillCut,Priority=2 })
	SM:AddTransition(nil, Atk1, { Bool = "DoAttack1" }, { Crossfade=AttackCut,Priority=2 })
	SM:AddTransition(nil, Atk2, { Bool = "DoAttack2" }, { Crossfade=AttackCut,Priority=2 })

	-- 귀환: 칼 짚고 기 모으기(recall) → (길어지면 recall_loop) → 순간이동 직전 칼을 머리 위로(recall_leadout).
	-- 순간이동하거나 끊기면(Recalling=false) 바로 Idle로
	From(Join(Calm, Moves), RecallIn, { Bool = "Recalling" }, 0.1, 3)
	SM:AddTransition(RecallIn, RecallLoop, { Finished = true }, { Crossfade = 0.1, Priority = 10 })
	From({ RecallIn, RecallLoop }, RecallFinish, { Bool = "RecallFinish" }, 0.12, 4)
	From({ RecallIn, RecallLoop }, Idle, { Bool = "Recalling", Value = false }, 0.1, 5)
	-- 마무리 중 끊기면 바로 Idle. 무사히 도착하면 마무리 모션을 끝까지 보여 주고 천천히(0.5초) 칼을 내린다
	SM:AddTransition(RecallFinish, Idle, { Bool = "RecallCancel" }, { Crossfade = 0.1, Priority = 5 })
	SM:AddTransition(RecallFinish, Idle, { Finished = true }, { Crossfade = 0.7, Priority = 10 })
	SM:AddTransition(RecallFinish, Run, Moving, { Crossfade = 0.25, Priority = 11 })

	-- 감정표현: 서 있을 때만. 움직이면 끊긴다
	local Standing = Join({ IdleLeadIn, Idle, Idle2, Idle3 }, Emotes)
	From(Standing, JokeIn, { Bool = "DoJoke" }, 0.15, 4)
	From(Standing, Taunt, { Bool = "DoTaunt" }, 0.15, 4)
	From(Standing, Laugh, { Bool = "DoLaugh" }, 0.15, 4)
	SM:AddTransition(JokeIn, JokeLoop, { Finished = true }, { Crossfade = 0.1, Priority = 10 })
	From({ Taunt, Laugh }, Idle, { Finished = true }, 0.2, 10)
	-- 춤: 시작 모션 후 반복
	From({ IdleLeadIn, Idle, Idle2, Idle3, JokeIn, JokeLoop, Taunt, Laugh }, DanceIn, { Bool = "Dancing" }, 0.2, 12)
	SM:AddTransition(DanceIn, Dance, { Finished = true }, { Crossfade = 0.1, Priority = 10 })
	From({ DanceIn, Dance }, Idle, { Bool = "Dancing", Value = false }, 0.2, 12)

	-- 대기 변형: Lua가 가끔 Idle2/Idle3을 켠다
	SM:AddTransition(Idle, Idle2, { Bool = "Idle2" }, { Crossfade = 0.25, Priority = 13 })
	SM:AddTransition(Idle, Idle3, { Bool = "Idle3" }, { Crossfade = 0.25, Priority = 13 })
	From({ IdleLeadIn, Idle2, Idle3 }, Idle, { Finished = true }, 0.25, 10)

	-- 이동
	From(Calm, Run, Moving, 0.12, 11)
	-- 직전 달리기의 보간 속도로 첫 평타를 즉시 취소하지 않는다.
	From(Actions, Run, { Bool="AttackMove" }, 0.12, 11)
	SM:AddTransition(Run, Idle, Stopped, { Crossfade = 0.15, Priority = 10 })
	-- 결정타 이속은 전용 질주, 진영 이속(홈가드)은 빠른 달리기
	SM:AddTransition(Run, RunQ, { Bool = "QBuff" }, { Crossfade = 0.1, Priority = 11 })
	SM:AddTransition(Run, RunHaste, { Bool = "Haste" }, { Crossfade = 0.1, Priority = 12 })
	SM:AddTransition(RunHaste, RunQ, { Bool = "QBuff" }, { Crossfade = 0.1, Priority = 9 })
	SM:AddTransition(RunQ, Run, { Bool = "QBuff", Value = false }, { Crossfade = 0.1, Priority = 11 })
	SM:AddTransition(RunHaste, Run, { Bool = "Haste", Value = false }, { Crossfade = 0.15, Priority = 11 })
	From({ RunQ, RunHaste }, Idle, Stopped, 0.15, 10)

	-- 동작 종료
	From(Actions, Idle, { Finished = true }, 0.15, 10)
	SM:AddTransition(E3, Idle, { Bool = "Spinning", Value = false }, { Crossfade = 0.15, Priority = 10 })
	SM:AddTransition(R, Idle, { Finished = true }, { Crossfade = 0.2, Priority = 10 })

	SM:SetInitialState(IdleLeadIn)
	G:SetRoot(SM)
	S.Graph = G
	if S.Dead then
		G:SetBool("Dead", true)
	end
end

-- 스킬이 평타 모션을 끊을 때, 아직 소비되지 않은 평타 트리거가 남아 있으면
-- 스킬이 끝난 뒤 뒤늦게 평타 모션이 튀어나온다. 스킬 시작 시 지운다.
local function ClearAttackTriggers()
	for _, Name in ipairs({ "DoAttack1", "DoAttack2", "DoQ" }) do
		S.Graph:SetBool(Name, false)
	end
end

-- 귀환 취소 (이동, 스킬, 공격, 피격 때 부른다). bSilent가 아니면 머리 위에 알린다.
-- bArrived: 무사히 순간이동해서 끝난 경우 (마무리 모션을 끊지 않는다)
local function CancelRecall(bSilent, bArrived)
	if S.RecallEnd == nil then
		return
	end
	S.RecallEnd = nil
	S.Graph:SetBool("RecallFinish", false)
	S.Graph:SetBool("RecallCancel", not bArrived)
	S.Graph:SetBool("Recalling", false)
	for _, Name in ipairs({ "RecallRing", "RecallGlow" }) do
		local Actor = S[Name]
		if Actor and Actor:IsValid() then
			Actor:Destroy()
		end
		S[Name] = nil
	end
	if not bSilent then
		Notice("귀환 취소")
	end
end

---------------------------------------------------------------------------
-- 이동
---------------------------------------------------------------------------
local function ReportNoNav()
	if S.UseNav == nil then
		print("[GarenDemo] NavMesh가 없어 직선 이동을 씁니다. Build > Build Navigation으로 구우면 길찾기를 씁니다.")
	end
	S.UseNav = false
end

-- 경로 이동. 플레이어는 컨트롤러의 길찾기를, 봇은 경로를 받아 직접 따라간다. NavMesh가 없으면 직선 이동.
-- 반환값: 길찾기 결과 문자열 ("Success", "PartialPath", "NoPath", "Error", 직선 이동이면 "Manual")
function C.MoveTo(Goal, Radius, ExtentH, ExtentV)
	if S.Dead then
		return "Error"
	end
	Radius = Radius or 12.0
	CancelRecall()
	S.ManualGoal = nil
	S.Path = nil
	S.Graph:SetBool("Dancing", false)
	for _, Name in ipairs({ "DoJoke", "DoTaunt", "DoLaugh" }) do
		S.Graph:SetBool(Name, false)
	end
	if S.UseNav ~= false then
		local Result, Points
		-- 플레이어도 같은 Lua 경로를 따른다. 엔진 추종기의 Blocked/정지 상태와
		-- Lua의 공격 추적 상태가 서로 다른 이동 명령을 내리지 않게 한다.
		Result, Points = E.FindNavPath(Goal, ExtentH, ExtentV)
		if Result == "Success" or Result == "PartialPath" then
			if not Points or #Points==0 then return "NoPath" end
			if Config.ValidatePath and not Config.ValidatePath(Points) then return "UnsafePath" end
			S.UseNav = true
			if Points then
				S.Path = Points
				S.PathIndex = 1
				S.PathRadius = Radius
				S.RouteGoal=Points[#Points]
				-- 질의 시작점은 현재 캡슐을 내비메시로 투영한 점이다. 이를 뒤쫓지 않는다.
				if #Points>1 and FlatDistance(Points[1],obj.Location)<400 then S.PathIndex=2 end
			end
			return Result
		end
		if Result ~= "NoNavigationData" then
			return Result
		end
		ReportNoNav()
	end
	if Config.ValidatePath and not Config.ValidatePath({Feet(obj),Goal}) then return "UnsafePath" end
	S.ManualGoal = Goal
	S.ManualRadius = Radius
	return "Manual"
end

-- 이미 조회·검증한 경로를 재조회 없이 따른다. 봇의 부분 경로/우회 복구에서도 사용한다.
function C.FollowPath(Points,Radius)
	if S.Dead or not Points or #Points==0 then return false end
	if Config.ValidatePath and not Config.ValidatePath(Points) then return false end
	CancelRecall()
	S.ManualGoal=nil;S.UseNav=true;S.Path=Points;S.PathIndex=1
	S.PathRadius=Radius or 80;S.RouteGoal=Points[#Points]
	if #Points>1 and FlatDistance(Points[1],obj.Location)<400 then S.PathIndex=2 end
	S.Graph:SetBool("Dancing",false)
	for _,Name in ipairs({"DoJoke","DoTaunt","DoLaugh"}) do S.Graph:SetBool(Name,false) end
	return true
end

-- 땅의 한 점으로 이동 (우클릭, 귀환 등). 목표를 넓은 범위로 내비메시에 붙인다.
-- 찍은 지점이 벽·장식물 위처럼 내비메시 밖이어도, 범위를 넓혀 가며 가장 가까운 걸을 수 있는 곳을 찾는다
local SnapExtents = {
	{ GoalExtentH, GoalExtentV },
	{ 3000.0, 1500.0 },
	{ 8000.0, 4000.0 },
}

-- 땅의 한 점으로 이동 (우클릭, 귀환 등). 끝내 갈 곳을 못 찾으면 하던 이동을 그대로 둔다
-- (실패한 길찾기를 엔진에 넘기면 이동이 멈춰 버리므로, 이동은 바꾸지 않는 FindNavPath로 먼저 확인한다)
function C.MoveToPoint(Goal, Radius)
	if S.UseNav == false then
		return C.MoveTo(Goal, Radius)
	end
	for _, Extent in ipairs(SnapExtents) do
		local Result, Points = E.FindNavPath(Goal, Extent[1], Extent[2])
		if Points ~= nil and #Points > 0 then
			-- 마지막 점은 내비메시 위이므로 작은 범위로 그대로 보낸다
			return C.MoveTo(Points[#Points], Radius, 200.0, 300.0)
		end
		if Result == "NoNavigationData" then
			return C.MoveTo(Goal, Radius) -- 내비메시가 아예 없으면 직선 이동
		end
	end
	return "NoPath"
end

function C.Stop()
	S.ManualGoal = nil
	S.Path = nil
	S.RouteGoal=nil
	if Config.Controlled and S.UseNav then
		-- 새 경로를 따라가려는 명령이 아니라 기존 컨트롤러 경로를 즉시 완료시킨다.
		E.MoveToLocation(Feet(obj), 10000.0,8000.0,4000.0)
	end
end

function C.Route()
	local Points={obj.Location}
	if S.Path then for Index=S.PathIndex or 1,#S.Path do Points[#Points+1]=S.Path[Index] end
	elseif S.ManualGoal then Points[#Points+1]=S.ManualGoal end
	return Points
end

function C.IsMoving()
	return S.ManualGoal ~= nil or S.Path ~= nil or (S.Speed or 0) > 30.0
end

-- 봇의 경로 따라가기와 직선 이동. 수평으로만 움직이고 높이는 캐릭터 이동 컴포넌트에 맡긴다.
local function UpdateDirectMove(DeltaTime)
	local Goal, Radius
	if S.Path ~= nil then
		while true do
			local Point = S.Path[S.PathIndex]
			if Point == nil then
				S.Path = nil
				S.RouteGoal=nil
				return
			end
			local bLast = S.PathIndex >= #S.Path
			local Accept = bLast and S.PathRadius or (20.0 * K)
			if FlatDistance(Point, obj.Location) > Accept then
				Goal, Radius = Point, Accept
				break
			end
			S.PathIndex = S.PathIndex + 1
		end
	elseif S.ManualGoal ~= nil then
		Goal, Radius = S.ManualGoal, S.ManualRadius
	else
		return
	end
	local Location = obj.Location
	local ToGoal = Flat(Goal - Location)
	local Distance = ToGoal:Length()
	if Distance <= Radius and S.Path == nil then
		S.ManualGoal = nil
		return
	end
	if Distance < 0.001 then
		return
	end
	local Step = math.min((S.CurrentMoveSpeed or MoveSpeed) * DeltaTime, Distance)
	local Direction = ToGoal / Distance
	local Next=Location + Direction * Step
	if S.UseNav and S.Path then Next=FVector(Next.x,Next.y,Goal.z+HalfHeight()+2) end
	obj.Velocity=FVector(0,0,0)
	obj.Location = Next
	if not S.Spinning then
		obj.Rotation = FRotator(0.0, math.deg(atan2(Direction.y, Direction.x)), 0.0)
	end
end

local function UpdateSpeed(DeltaTime)
	local Location = obj.Location
	local Speed = 0.0
	if S.LastLocation ~= nil and DeltaTime > 0.0 then
		Speed = FlatDistance(Location, S.LastLocation) / DeltaTime
	end
	S.LastLocation = Location
	-- 프레임마다 튀는 값을 부드럽게
	S.Speed = (S.Speed or 0.0) * 0.6 + Speed * 0.4
	S.Graph:SetFloat("Speed", S.Speed)
	S.Graph:SetBool("AttackMove",(S.ManualGoal~=nil or S.Path~=nil) and Speed>30)
	-- E 회전 중: 몸이 보는 방향 대비 이동 방향(-180~180도). 서 있으면 0 (정면 모션)
	local SpinAngle = 0.0
	if S.Spinning and S.Speed > 30.0 and S.MoveFrom ~= nil then
		local Delta = Flat(Location - S.MoveFrom)
		if Delta:Length() > 1.0 then
			local MoveYaw = math.deg(atan2(Delta.y, Delta.x))
			SpinAngle = (MoveYaw - (S.SpinFacing or MoveYaw) + 540.0) % 360.0 - 180.0
		end
	end
	S.MoveFrom = Location
	S.SpinAngleSmooth = (S.SpinAngleSmooth or 0.0) * 0.7 + SpinAngle * 0.3
	if math.abs(SpinAngle) > 150.0 then
		S.SpinAngleSmooth = SpinAngle -- 뒤쪽은 -180/180이 같은 모션이라 섞지 않고 바로 맞춘다
	end
	S.Graph:SetFloat("SpinAngle", S.SpinAngleSmooth)
	if S.Speed > 30.0 then
		S.Graph:SetBool("Dancing", false)
	end
end

local function Teleport(Location)
	obj.Location = Location
	obj.Velocity = FVector(0, 0, 0)
	S.LastLocation = Location
	S.Speed = 0.0
	S.Graph:SetFloat("Speed", 0.0)
	-- 새 위치에서 경로를 정지해야 이전 이동 목표로 되돌아가지 않는다.
	C.Stop()
end

-- 진영 위치를 내비메시 위로 붙인다. 시작 위치(맵 가운데)에서 진영까지 경로를 물어 마지막 점을 쓴다.
local function ResolveHome()
	local Base = Bases[Team]
	local Sign=Team=="Blue" and 1 or -1
	for _,Offset in ipairs({{0,0},{600,600},{1000,1000},{1200,400},{400,1200}}) do
		local Goal=FVector(Base.x+Sign*Offset[1],Base.y+Sign*Offset[2],obj.Location.z-HalfHeight())
		local Status,Points=E.FindNavPath(Goal,1200,1500)
		local Last=Points and Points[#Points]
		if Last and FlatDistance(Last,Goal)<=1500 then return Last+FVector(0,0,HalfHeight()+2) end
		if Status=="NoNavigationData" then return FVector(Base.x,Base.y,obj.Location.z+2) end
	end
	-- 도달할 수 없는 우물 좌표로 강제 이동하면 캡슐이 지형에 끼므로 안전한 씬 시작점을 쓴다.
	return obj.Location+FVector(0,0,2)
end

---------------------------------------------------------------------------
-- 피해와 사망
---------------------------------------------------------------------------
local function DestroyActor(Name)
	local Actor = S[Name]
	if Actor and Actor:IsValid() then
		Actor:Destroy()
	end
	S[Name] = nil
end

local function DestroySpinFX()
	DestroyActor("SpinRing")
	for _, Blade in ipairs(S.SpinBlades or {}) do
		if Blade:IsValid() then
			Blade:Destroy()
		end
	end
	S.SpinBlades = nil
end

local function EndSpin()
	if S.Spinning then
		S.Spinning = false
		S.Graph:SetBool("Spinning", false)
		obj.OrientRotationToMovement = true
	end
	DestroySpinFX()
end

local function DamageNumber(Amount, bBig, bShielded)
	local Jitter = 40 * K
	local Base = obj.Location + FVector(math.random(-Jitter, Jitter), math.random(-Jitter, Jitter), 180 * K)
	local Text = tostring(Amount)
	if bBig then
		Text = Text .. "!"
	end
	if bShielded then
		Text = Text .. " (용기)"
	end
	FX.FloatText(Text, Base, (bBig and 90 or 64) * K, 90 * K, 0.8)
end

local function Die()
	S.Dead = true
	S.PotionUntil=nil
	CancelRecall(true)
	S.RespawnAt = Now() + RespawnDelay
	S.AttackTarget = false
	EndSpin()
	C.Stop()
	ClearAttackTriggers()
	S.Graph:SetBool("DoR", false)
	S.Graph:SetBool("Dancing", false)
	S.Graph:SetBool("Dead", true)
	S.QReadyUntil = nil
	S.QSpeedUntil = nil
	S.WUntil = nil
	E.SetGameValue(Key(Team, "Deaths"), E.GetGameValue(Key(Team, "Deaths"), 0) + 1)
	-- 포탑/미니언에게 혼자 죽으면 상대 챔피언의 킬로 계산하지 않는다.
	local ChampionKill = S.LastChampionDamagedAt ~= nil and Now() - S.LastChampionDamagedAt <= 10
	local VictimStreak=E.GetGameValue(Key(Team,"KillStreak"),0)
	E.SetGameValue(Key(Team,"KillStreak"),0)
	local Message=Config.Controlled and "처형당했습니다." or "적이 처형당했습니다."
	if ChampionKill then
		E.SetGameValue(Key(EnemyTeam, "Kills"), E.GetGameValue(Key(EnemyTeam, "Kills"), 0) + 1)
		E.SetGameValue(Key(EnemyTeam,"PendingGold"), E.GetGameValue(Key(EnemyTeam,"PendingGold"),0)+300)
		E.SetGameValue(Key(EnemyTeam,"PendingXP"), E.GetGameValue(Key(EnemyTeam,"PendingXP"),0)+186+42*(S.Level-1))
		local Streak=E.GetGameValue(Key(EnemyTeam,"KillStreak"),0)+1
		E.SetGameValue(Key(EnemyTeam,"KillStreak"),Streak)
		local Name=EnemyTeam=="Blue" and "가렌" or "적 가렌"
		Message=Config.Controlled and "처치당했습니다." or "적을 처치했습니다!"
		if E.GetGameValue("GarenDemo.FirstBlood",0)<0.5 then
			E.SetGameValue("GarenDemo.FirstBlood",1)
			Message="선취점! "..Message
		elseif VictimStreak>=3 then Message="연속 킬 차단! "..Message
		else
			local Lines={[3]="님이 학살 중입니다!",[4]="님이 적을 지배하고 있습니다!",[5]="님이 미쳐 날뛰고 있습니다!",[6]="님을 도저히 막을 수 없습니다!",[7]="님이 전설의 출현을 알립니다!"}
			if Streak>=3 then Message=Name..Lines[math.min(7,Streak)] end
		end
	end
	Publish()
	Floating.Announce(Message,4,2)
end

local function RespawnNow()
	S.Dead = false
	S.HP = MaxHP
	S.LastChampionDamagedAt = nil
	S.Graph:SetBool("Dead", false)
	S.Graph:SetBool("Respawn", true)
	Teleport(S.Home)
	S.HasteUntil = Now() + HasteDuration
	Publish()
	-- 부활: 발밑에서 퍼지는 빛
	local At = Feet(obj)
	FX.GroundGlow(At, FX.Gold, 360 * K, 0.8, 0.9)
	FX.GroundRing(At, FX.White, 60 * K, 320 * K, 0.5, 1.0)
end

-- 상대가 넣어 둔 피해를 꺼내 체력에 반영한다
local function TakePendingDamage()
	local PendingKey = Key(Team, "PendingDamage")
	local Pending = E.GetGameValue(PendingKey, 0)
	local TrueKey=Key(Team,"PendingTrueDamage")
	local TrueDamage=E.GetGameValue(TrueKey,0)
	if Pending <= 0 and TrueDamage <= 0 then
		return
	end
	local BigKey = Key(Team, "PendingBig")
	local bBig = E.GetGameValue(BigKey, 0) > 0.5
	E.SetGameValue(PendingKey, 0)
	E.SetGameValue(TrueKey,0)
	E.SetGameValue(BigKey, 0)
	local ChampionHit = E.GetGameValue(Key(Team, "PendingChampionHit"), 0) > 0.5
	E.SetGameValue(Key(Team, "PendingChampionHit"), 0)
	if S.Dead then
		return
	end
	if ChampionHit then
		S.LastChampionDamagedAt = Now()
		S.ItemRegenUntil=Now()+8
		S.ItemRegenRate=C.Stats.HitRegenMax*math.min(1,(1-S.HP/MaxHP)/0.75)/8
	end
	local bShielded = C.WActive()
	local Armor=C.Stats.Armor
	if Now()<E.GetGameValue(Key(Team,"ArmorShredUntil"),0) then Armor=Armor*0.75 end
	local Amount = Pending*100/(100+Armor)
	if bShielded then
		Amount = Amount * (1.0 - WReduction)
		local Shield = S.WShield
		if Shield and Shield:IsValid() then
			FX.Flash(obj.Location, FX.Blue, 160 * K, 0.15)
		end
	end
	Amount=Amount+TrueDamage
	if Now()<(S.ShieldUntil or 0) then
		local Absorbed=math.min(S.ShieldHP or 0,Amount)
		S.ShieldHP=(S.ShieldHP or 0)-Absorbed
		Amount=Amount-Absorbed
	end
	S.HP = S.HP - Amount
	S.LastDamagedAt = Now()
	S.HasteUntil = nil
	CancelRecall()
	DamageNumber(math.floor(Amount + 0.5), bBig, bShielded)
	if S.HP <= 0 then
		S.HP = 0
		Die()
	end
end

---------------------------------------------------------------------------
-- 평타
---------------------------------------------------------------------------
local function ScheduleHit(Delay, Fn)
	E.StartCoroutine(function()
		wait(Delay)
		if not Turrets.Winner then Fn() end
	end)
end

-- 지금 평타 대상. 미니언이면 (액터, 미니언), 상대 가렌이면 (액터, nil), 없으면 nil
local function AttackVictim()
	if S.TargetTurret ~= nil then
		return Turrets.Alive(S.TargetTurret) and S.TargetTurret.Actor or nil, nil, S.TargetTurret
	end
	local Minion = S.TargetMinion
	if Minion ~= nil then
		if Minions.Alive(Minion) and Vision.Visible(Team,Minion.Actor.Location) then
			return Minion.Actor, Minion
		end
		return nil
	end
	return LiveEnemy()
end

-- 대상의 발 위치 (가렌은 캡슐 중심에서 내리고, 미니언 액터는 원점이 발이다)
local function VictimFeet(Actor, Minion, Turret)
	if Minion ~= nil or Turret ~= nil then
		return Actor.Location
	end
	return Feet(Actor)
end

local function DamageMinion(Minion, Amount)
	S.HasteUntil = nil
	if Minions.Damage(Minion, Amount, Team) then
		S.CourageStacks=math.min(150,(S.CourageStacks or 0)+1)
		RefreshStats()
	end
end

local function BasicAttack(Target, TargetMinion, TargetTurret)
	local T = Now()
	S.NextAttackTime = T + AttackInterval
	S.AttackWindupUntil=T+AttackHitDelay
	S.Speed=0
	S.LastLocation=FVector(obj.Location.x,obj.Location.y,obj.Location.z)
	S.Graph:SetFloat("Speed",0)
	S.Graph:SetBool("AttackMove",false)
	obj.Velocity=FVector(0,0,0)
	ClearAttackTriggers()
	FaceTowards(Target.Location)

	local bQ = C.QEmpowered()
	local Damage = AttackDamage
	if bQ then
		S.QReadyUntil = nil
		Damage = Damage + QBonusDamage
		S.Graph:SetBool("DoQ", true)
	else
		S.AttackFlip = not S.AttackFlip
		S.Graph:SetBool(S.AttackFlip and "DoAttack1" or "DoAttack2", true)
	end

	local Flip = S.AttackFlip
	ScheduleHit(AttackHitDelay, function()
		-- 휘두르는 사이에 죽었거나 상대가 멀어졌으면 빗나간다
		local Victim
		if TargetTurret ~= nil then
			Victim = Turrets.Alive(TargetTurret) and TargetTurret.Actor or nil
		elseif TargetMinion ~= nil then
			Victim = Minions.Alive(TargetMinion) and TargetMinion.Actor or nil
		else
			Victim = LiveEnemy()
		end
		local Range = AttackRange + (TargetTurret and Turrets.SurfaceRadius(TargetTurret,obj.Location) or 0)
		if S.Dead or Victim == nil or FlatDistance(Victim.Location, obj.Location) > Range * 1.4 then
			return
		end
		if TargetTurret ~= nil then
			S.HasteUntil = nil
			Turrets.Damage(TargetTurret, Damage)
		elseif TargetMinion ~= nil then
			DamageMinion(TargetMinion, Damage+(C.Stats.MinionDamage or 0))
		else
			DealDamage(Damage, bQ)
			if bQ then E.SetGameValue(Key(EnemyTeam,"SilencedUntil"),Now()+1.5) end
		end
		local VictimAt = VictimFeet(Victim, TargetMinion, TargetTurret)
		local Yaw = YawTo(obj.Location, Victim.Location)
		local SlashAt = Feet(obj) + FVector(0, 0, ChestHeight * 0.8)
		local HitAt = VictimAt + FVector(0, 0, ChestHeight * (TargetMinion and 0.7 or 1.0))
		if bQ then
			-- 결정타: 머리 위로 내려찍는 금빛 충격
			FX.Slash(SlashAt, Yaw, 420 * K, FX.Gold, 0.25, Flip)
			FX.GroundGlow(VictimAt, FX.Gold, 420 * K, 0.6, 1.0)
			FX.GroundRing(VictimAt, FX.Gold, 80 * K, 380 * K, 0.4, 1.0)
			FX.Flash(HitAt, FX.Gold, 220 * K, 0.3)
			if not TargetTurret then FX.FloatText("침묵!", HitAt + FVector(0, 0, 120 * K), 50 * K, 40 * K, 0.8) end
			if Config.Controlled then
				Impact(0.6, 0.07, 0.05)
			end
		else
			FX.Slash(SlashAt, Yaw, 300 * K, FX.White, 0.18, Flip)
			FX.Flash(HitAt, FX.White, 120 * K, 0.18)
		end
	end)
end

-- 상대를 평타 대상으로 잡는다. 사거리 밖이면 다가간다.
function C.AttackEnemy()
	if S.Dead or LiveEnemy() == nil then
		return false
	end
	if not S.AttackTarget then
		S.NextChaseUpdate = 0.0
	end
	CancelRecall()
	S.AttackTarget = true
	S.TargetMinion = nil
	S.TargetTurret = nil
	S.Graph:SetBool("Dancing", false)
	return true
end

-- 미니언을 평타 대상으로 잡는다
function C.AttackMinion(Minion)
	if S.Dead or Minion == nil or not Minions.Alive(Minion) then
		return false
	end
	if not S.AttackTarget or S.TargetMinion ~= Minion then
		S.NextChaseUpdate = 0.0
	end
	CancelRecall()
	S.AttackTarget = true
	S.TargetMinion = Minion
	S.TargetTurret = nil
	S.Graph:SetBool("Dancing", false)
	return true
end

-- 클릭 지점 근처의 적 미니언 (없으면 nil)
function C.PickMinion(Point, Radius)
	local Minion=Minions.Pick(Team, Point, Radius)
	return Minion and Vision.Visible(Team,Minion.Actor.Location) and Minion or nil
end

-- 가장 가까운 적 미니언과 거리
function C.NearestMinion(Range)
	local Minion,Distance=Minions.Nearest(Team, obj.Location, Range)
	if Minion and Vision.Visible(Team,Minion.Actor.Location) then return Minion,Distance end
end

function C.TargetIsMinion()
	return S.AttackTarget == true and S.TargetMinion ~= nil
end

function C.AttackTurret(Turret)
	if S.Dead or not Turrets.Attackable(Turret) or Turret.Team == Team then return false end
	if not S.AttackTarget or S.TargetTurret ~= Turret then S.NextChaseUpdate = 0 end
	CancelRecall()
	S.AttackTarget, S.TargetTurret, S.TargetMinion = true, Turret, nil
	S.Graph:SetBool("Dancing", false)
	return true
end

function C.PickTurret(Point) return Turrets.Pick(Team, Point) end
function C.PickTurretRay(Origin, Direction, Hit) return Turrets.PickRay(Team, Origin, Direction, Hit) end

function C.StopAttack()
	S.AttackTarget = false
	S.TargetMinion = nil
	S.TargetTurret = nil
	S.AttackMoveGoal = nil
end

function C.AttackMove(Goal, OnCursor)
	if S.Dead or Turrets.Winner then return false end
	C.StopAttack()
	S.AttackMoveGoal,S.AttackOnCursor=Goal,OnCursor
	C.MoveToPoint(Goal,80)
	return true
end

local function UpdateAttackMove()
	local Goal=S.AttackMoveGoal
	if not Goal or S.AttackTarget then return end
	local At=S.AttackOnCursor and Goal or obj.Location
	local Best,Score=nil,math.huge
	for _,Minion in ipairs(Minions.List) do
		if Minion.Team~=Team and Minions.Alive(Minion) and FlatDistance(Minion.Actor.Location,obj.Location)<=600*K
			and Vision.Visible(Team,Minion.Actor.Location) then
			local D=FlatDistance(Minion.Actor.Location,At)
			if D<Score then Best,Score=Minion,D end
		end
	end
	local Enemy=LiveEnemy()
	if Enemy and FlatDistance(Enemy.Location,obj.Location)<=600*K and FlatDistance(Enemy.Location,At)<Score then C.AttackEnemy(); return end
	if Best then C.AttackMinion(Best); return end
	if FlatDistance(Goal,obj.Location)<120 then S.AttackMoveGoal=nil; C.Stop()
	elseif Now()>=(S.AttackMoveRepath or 0) then S.AttackMoveRepath=Now()+0.5; C.MoveToPoint(Goal,80) end
end

local function UpdateAttack()
	if not S.AttackTarget then
		return
	end
	local Target, TargetMinion, TargetTurret = AttackVictim()
	if Target == nil then
		S.AttackTarget = false
		S.TargetMinion = nil
		S.TargetTurret = nil
		return
	end

	local T = Now()
	-- 회전 중에는 이동 경로를 공격 정지 처리로 지우지 않는다.
	-- E 추격/플레이어 이동은 유지하고 평타만 잠시 보류한다.
	if S.Spinning then return end
	local Distance = FlatDistance(Target.Location, obj.Location)
	local Range = AttackRange + (TargetTurret and Turrets.SurfaceRadius(TargetTurret,obj.Location) or 0)
	if Distance > Range then
		-- 대상이 사거리 밖이면 0.25초마다 경로를 다시 잡는다
		if T >= (S.NextChaseUpdate or 0.0) then
			S.NextChaseUpdate = T + 0.25
			-- 상대 중심은 캡슐 높이만큼 떠 있다. 발밑 위치를 넓은 범위로 내비메시에 붙여야 길을 찾는다.
			local Result
			if Config.Chase then Result=Config.Chase(VictimFeet(Target,TargetMinion,TargetTurret),Range*0.85)
			else Result=C.MoveTo(VictimFeet(Target, TargetMinion, TargetTurret), Range * 0.9, GoalExtentH, GoalExtentV) end
			if Result == "NoPath" or Result == "Error" or Result=="UnsafePath" then
				-- 갈 수 없으면 추적을 멈춘다 (0.25초마다 같은 실패를 반복하지 않게)
				S.AttackTarget = false
			end
		end
		return
	end

	if S.ManualGoal ~= nil or S.Path ~= nil or (Config.Controlled and S.UseNav and (S.Speed or 0) > 30.0) then
		C.Stop()
	end
	if T >= (S.NextAttackTime or 0.0) then
		BasicAttack(Target, TargetMinion, TargetTurret)
	end
end

---------------------------------------------------------------------------
-- 스킬
---------------------------------------------------------------------------
-- Q 결정타: 이동 속도 증가 + 다음 평타 강화
function C.CastQ()
	if not C.CanCast("Q") then return false end
	local T = Now()
	if T < (S.QReadyAt or 0.0) then
		CooldownNotice("Q", S.QReadyAt)
		return false
	end
	CancelRecall(true)
	S.QReadyAt = T + C.Stats.Cooldowns.Q
	S.QReadyUntil = T + QWindow
	S.QSpeedUntil = T + QSpeedDuration
	S.NextAttackTime = math.min(S.NextAttackTime or 0.0, T) -- 결정타는 평타 타이머를 초기화한다
	local At = Feet(obj)
	FX.GroundRing(At, FX.Gold, 80 * K, 300 * K, 0.35, 1.0)
	FX.GroundGlow(At, FX.Gold, 260 * K, 0.45, 0.9)
	FX.Flash(At + FVector(0, 0, ChestHeight), FX.Gold, 160 * K, 0.25)
	Notice("결정타!")
	return true
end

-- 결정타 이동 속도 증가 (+ 발밑 금빛 잔상)
local function UpdateQBuff()
	local T = Now()
	local bActive = S.QSpeedUntil ~= nil and T < S.QSpeedUntil
	local bHaste = C.HasHaste()
	if not bHaste then
		S.HasteUntil = nil
	end
	local Speed = MoveSpeed * (1.0 + (bActive and QSpeedBonus or 0.0) + (bHaste and HasteBonus or 0.0))
	if Speed ~= S.CurrentMoveSpeed or bActive ~= S.QBuffApplied or bHaste ~= S.HasteApplied then
		S.QBuffApplied = bActive
		S.HasteApplied = bHaste
		obj.MaxWalkSpeed = Speed
		S.CurrentMoveSpeed = Speed
		S.Graph:SetBool("QBuff", bActive)
		S.Graph:SetBool("Haste", bHaste)
		if not bActive then
			S.QSpeedUntil = nil
		end
	end
	-- 홈가드: 달리는 동안 발밑에 파란 잔상
	if bHaste and (S.Speed or 0.0) > 30.0 and T >= (S.NextHasteTrail or 0.0) then
		S.NextHasteTrail = T + 0.08
		FX.GroundGlow(Feet(obj), FX.Blue, 160 * K, 0.4, 0.7)
	end
	-- 버프 동안 발밑을 따라다니는 금빛 오라
	if bActive then
		local At = Feet(obj) + FVector(0, 0, FX.GroundLift + 2)
		if S.QAura == nil or not S.QAura:IsValid() then
			S.QAura = FX.Spawn("Plane", At, nil, 260 * K / 100.0, FX.Gold, 0.8, FX.Tex.Ring)
		end
		local Pulse = 0.8 + 0.2 * math.sin(T * 14.0)
		local Remain = math.min(1.0, (S.QSpeedUntil - T) / 0.3)
		local Size = 260 * K * Pulse / 100.0
		S.QAura.Location = At
		S.QAura.Scale = FVector(Size, Size, Size)
		S.QAura:SetEffectColor(FX.Gold[1], FX.Gold[2], FX.Gold[3], 0.8 * Remain)
	else
		DestroyActor("QAura")
	end
	-- 달리는 동안 뒤에 남는 금빛 잔상
	if bActive and (S.Speed or 0.0) > 30.0 and T >= (S.NextQTrail or 0.0) then
		S.NextQTrail = T + 0.05
		FX.GroundGlow(Feet(obj), FX.Gold, 200 * K, 0.45, 1.0)
		FX.Flash(Feet(obj) + FVector(0, 0, ChestHeight * 0.6), FX.Gold, 60 * K, 0.2)
	end
end

-- W 용기: 잠깐 받는 피해 감소. 몸을 감싸는 파란 보호막과 발밑 오라
function C.CastW()
	if not C.CanCast("W") then return false end
	local T = Now()
	if T < (S.WReadyAt or 0.0) then
		CooldownNotice("W", S.WReadyAt)
		return false
	end
	CancelRecall(true)
	S.WReadyAt = T + C.Stats.Cooldowns.W
	S.WUntil = T + WDuration
	S.ShieldHP=Balance.WShield[S.Ranks.W]+C.Stats.BonusHP*0.18
	S.ShieldUntil=T+0.75
	local At = Feet(obj)
	FX.GroundRing(At, FX.Blue, 380 * K, 120 * K, 0.35, 1.0)
	FX.GroundGlow(At, FX.Blue, 320 * K, 0.5, 1.0)
	FX.Flash(obj.Location, FX.Blue, 260 * K, 0.3)
	DestroyActor("WShield")
	DestroyActor("WRing")
	-- Sphere 메시는 반지름 100cm. 캡슐(반지름 81, 반높이 225)을 감싸도록 세로로 늘린다
	S.WShield = FX.Spawn("Sphere", obj.Location, nil, 1.0, FX.Blue, 0.14)
	S.WRing = FX.Spawn("Plane", At + FVector(0, 0, FX.GroundLift + 3), nil, 300 * K / 100.0, FX.Blue, 0.9, FX.Tex.Ring)
	Notice("용기!")
	return true
end

local function UpdateW()
	if not C.WActive() then
		if S.WShield or S.WRing then
			DestroyActor("WShield")
			DestroyActor("WRing")
			S.WUntil = nil
		end
		return
	end
	local T = Now()
	local Alpha = math.min(1.0, (S.WUntil - T) / 0.3) -- 끝날 때 페이드
	local Pulse = 1.0 + 0.06 * math.sin(T * 9.0)
	if S.WShield and S.WShield:IsValid() then
		S.WShield.Location = obj.Location
		S.WShield.Scale = FVector(1.45 * Pulse, 1.45 * Pulse, 2.5 * Pulse)
		S.WShield:SetEffectColor(FX.Blue[1], FX.Blue[2], FX.Blue[3], 0.14 * Alpha)
	end
	if S.WRing and S.WRing:IsValid() then
		local Size = 300 * K * (0.92 + 0.08 * math.sin(T * 6.0)) / 100.0
		S.WRing.Location = Feet(obj) + FVector(0, 0, FX.GroundLift + 3)
		S.WRing.Rotation = FRotator(0, (T * 120.0) % 360.0, 0)
		S.WRing.Scale = FVector(Size, Size, Size)
		S.WRing:SetEffectColor(FX.Blue[1], FX.Blue[2], FX.Blue[3], 0.9 * Alpha)
	end
	-- 몸 주위로 피어오르는 파란 불씨
	if T >= (S.NextWSpark or 0.0) then
		S.NextWSpark = T + 0.12
		local Angle = math.random() * math.pi * 2
		local Offset = FVector(math.cos(Angle), math.sin(Angle), 0) * (110 * K)
		FX.Flash(Feet(obj) + Offset + FVector(0, 0, ChestHeight * (0.3 + math.random() * 0.9)), FX.Blue, 50 * K, 0.25)
	end
end

-- E 심판: 회전하며 주변에 지속 피해 (회전 중 이동 가능)
function C.CastE()
	if not C.CanCast("E") then return false end
	local T = Now()
	if S.Spinning then
		if T<(S.SpinStarted or T)+1 then return false end
		EndSpin()
		S.EReadyAt=T+C.Stats.Cooldowns.E
		return true
	end
	if T < (S.EReadyAt or 0.0) then
		CooldownNotice("E", S.EReadyAt)
		return false
	end
	CancelRecall(true)
	S.EReadyAt = T + EDuration + C.Stats.Cooldowns.E
	S.Spinning = true
	S.SpinStarted=T
	S.SpinEnd = T + EDuration
	S.SpinTicks=0
	S.SpinCount=7+math.floor(C.Stats.AttackSpeedBonus/0.25)
	ETickInterval=EDuration/S.SpinCount
	S.NextSpinTick = T+ETickInterval
	S.SpinYaw = 0.0
	-- 회전하는 동안 몸 방향을 고정하고(가까운 적이 있으면 적을 본다) 다리 모션을 이동 방향에 맞춘다
	S.SpinFacing = obj.Rotation.yaw
	obj.OrientRotationToMovement = false
	ClearAttackTriggers()
	S.Graph:SetBool("Dancing", false)
	S.Graph:SetBool("Spinning", true)

	-- 회전 이펙트: 발밑 범위 링 + 몸 둘레를 도는 칼날 궤적 두 장. UpdateE가 따라다니게 한다
	local At = Feet(obj)
	S.SpinRing = FX.Spawn("Plane", At + FVector(0, 0, FX.GroundLift), nil, ERadius * 2 / 100.0, FX.Gold, 0.35, FX.Tex.Ring)
	S.SpinBlades = {
		FX.Spawn("Plane", At + FVector(0, 0, ChestHeight * 0.7), nil, ERadius * 1.7 / 100.0, FX.Gold, 0.9, FX.Tex.Slash),
		FX.Spawn("Plane", At + FVector(0, 0, ChestHeight * 0.55), nil, ERadius * 1.5 / 100.0, FX.White, 0.7, FX.Tex.Slash),
	}
	return true
end

local function UpdateE(DeltaTime)
	if not S.Spinning then
		return
	end
	local T = Now()

	local Near = LiveEnemy()
	if Near and FlatDistance(Near.Location, obj.Location) <= ERadius * 1.6 then
		S.SpinFacing = YawTo(obj.Location, Near.Location)
	end
	obj.Rotation = FRotator(0.0, S.SpinFacing or obj.Rotation.yaw, 0.0)

	local At = Feet(obj)
	S.SpinYaw = (S.SpinYaw + 900.0 * DeltaTime) % 360.0
	local Alpha = math.min(1.0, (S.SpinEnd - T) / 0.3) -- 끝날 때 살짝 페이드
	if S.SpinRing and S.SpinRing:IsValid() then
		S.SpinRing.Location = At + FVector(0, 0, FX.GroundLift)
		S.SpinRing:SetEffectColor(FX.Gold[1], FX.Gold[2], FX.Gold[3], 0.35 * Alpha)
	end
	for I, Blade in ipairs(S.SpinBlades or {}) do
		if Blade:IsValid() then
			Blade.Location = At + FVector(0, 0, ChestHeight * (I == 1 and 0.7 or 0.55))
			Blade.Rotation = FRotator(0, S.SpinYaw + (I - 1) * 180.0, 0)
			local Color = I == 1 and FX.Gold or FX.White
			Blade:SetEffectColor(Color[1], Color[2], Color[3], (I == 1 and 0.9 or 0.7) * Alpha)
		end
	end

	while T >= S.NextSpinTick and (S.SpinTicks or 0)<S.SpinCount do
		S.SpinTicks=S.SpinTicks+1
		S.NextSpinTick = S.NextSpinTick + ETickInterval
		ETickDamage=Balance.EDamage[S.Ranks.E]+(S.Level-1)*0.5+Balance.ERatio[S.Ranks.E]*AttackDamage
		local Target = LiveEnemy()
		local NearestMinion,MinionDistance=Minions.Nearest(Team,obj.Location,ERadius)
		local ChampionDistance=Target and FlatDistance(Target.Location,obj.Location) or math.huge
		if Target and FlatDistance(Target.Location, obj.Location) <= ERadius then
			DealDamage(ETickDamage*(ChampionDistance<=(MinionDistance or math.huge) and 1.25 or 1), false)
			if S.SpinTicks>=6 then E.SetGameValue(Key(EnemyTeam,"ArmorShredUntil"),Now()+6) end
			FX.Flash(Feet(Target) + FVector(0, 0, ChestHeight), FX.Gold, 110 * K, 0.15)
		end
		Minions.ForEachEnemyInRadius(Team, obj.Location, ERadius, function(Minion)
			FX.Flash(Minion.Actor.Location + FVector(0, 0, ChestHeight * 0.6), FX.Gold, 90 * K, 0.15)
			DamageMinion(Minion, ETickDamage*(Minion==NearestMinion and (MinionDistance or math.huge)<ChampionDistance and 1.25 or 1))
		end)
	end
	if T>=S.SpinEnd then EndSpin() end
end

-- R 데마시아의 정의: 사거리 안 상대에게 하늘에서 검이 떨어진다 (잃은 체력 비례 피해)
function C.CastR()
	if not C.CanCast("R") then return false end
	local T = Now()
	if T < (S.RReadyAt or 0.0) then
		CooldownNotice("R", S.RReadyAt)
		return false
	end
	local Target = LiveEnemy()
	if Target == nil or FlatDistance(Target.Location, obj.Location) > RRange then
		if Config.Controlled then
			Notice("사거리 밖")
			-- 사거리를 바닥에 잠깐 보여 준다
			FX.GroundRing(Feet(obj), FX.Gold, RRange * 2, RRange * 2, 0.5, 0.6)
		end
		return false
	end
	CancelRecall(true)
	S.RReadyAt = T + C.Stats.Cooldowns.R
	S.RCastingUntil=T+RHitDelay
	EndSpin()
	C.Stop()
	FaceTowards(Target.Location)
	S.Graph:SetBool("Dancing", false)
	ClearAttackTriggers()
	S.Graph:SetBool("DoR", true)
	S.NextAttackTime = T + 1.2
	FX.JusticeSword(Feet(Target), RHitDelay, function()
		if not S.Dead and C.EnemyAlive() then
			DealTrueDamage(C.RDamage())
		end
		FX.FloatText("데마시아!", Feet(obj) + FVector(0, 0, HeadHeight + 60 * K), 70 * K, 70 * K, 1.0)
		-- 내가 쓰든 맞든 플레이어 화면이 흔들린다
		Impact(1.0, Config.Controlled and 0.1 or nil, 0.05)
	end)
	return true
end

-- D 점화: 사거리 안 상대를 5초 동안 불태운다
function C.CastIgnite()
	if not C.CanCast("D") then return false end
	local T = Now()
	if T < (S.DReadyAt or 0.0) then
		CooldownNotice("D", S.DReadyAt)
		return false
	end
	local Target = LiveEnemy()
	if Target == nil or FlatDistance(Target.Location, obj.Location) > IgniteRange then
		if Config.Controlled then
			Notice("사거리 밖")
			FX.GroundRing(Feet(obj), FX.Fire, IgniteRange * 2, IgniteRange * 2, 0.5, 0.6)
		end
		return false
	end
	CancelRecall(true)
	S.DReadyAt = T + IgniteCooldown
	E.SetGameValue(Key(EnemyTeam,"GrievousUntil"),T+IgniteTicks)
	local DamagePerTick=IgniteTickDamage
	local HitAt = Feet(Target) + FVector(0, 0, ChestHeight)
	FX.Flash(HitAt, FX.Fire, 240 * K, 0.35)
	FX.GroundRing(Feet(Target), FX.Fire, 320 * K, 120 * K, 0.4, 1.0)
	FX.FloatText("점화!", HitAt + FVector(0, 0, 140 * K), 55 * K, 50 * K, 0.8)
	-- 0.25초마다 불꽃을 띄우고, 1초마다 피해를 넣는다
	E.StartCoroutine(function()
		local Steps = IgniteTicks * 4
		for Step = 1, Steps do
			wait(0.25)
			local Victim = C.EnemyAlive() and C.Enemy() or nil
			if Victim == nil then
				return
			end
			FX.Burn(Feet(Victim) + FVector(0, 0, ChestHeight * 0.9), 110 * K)
			if Step % 4 == 0 then
				DealTrueDamage(DamagePerTick)
			end
		end
	end)
	return true
end

-- F 점멸: Direction(수평 단위 벡터) 쪽으로 최대 400 순간이동. 벽 앞에서 멈춘다
function C.CastFlash(Direction, Distance)
	if not C.CanCast("F") then return false end
	local T = Now()
	if T < (S.FlashReadyAt or 0.0) then
		CooldownNotice("F", S.FlashReadyAt)
		return false
	end
	Distance = math.min(Distance or FlashRange, FlashRange)
	local From = Feet(obj)
	if Distance < 1.0 then
		if Config.Controlled then Notice("점멸 불가") end
		return false
	end
	local Goal = From + Direction * Distance
	-- 경로 중간의 얇은 벽은 넘되 착지 지점은 걸을 수 있는 바닥이어야 한다.
	local Status,Points=E.FindNavPath(Goal,FlashRadius,150*K)
	if Status~="NoNavigationData" then
		local Last=Points and Points[#Points]
		if not Last or FlatDistance(Last,Goal)>FlashRadius then return false end
		Goal=Last
	end
	-- 낭떠러지나 급경사로는 점멸하지 않는다. 실패하면 쿨타임을 쓰지 않는다.
	local Ground = E.LineTrace(Goal + FVector(0, 0, 100 * K), Goal - FVector(0, 0, 150 * K), "Visibility", obj)
	if Ground == nil or Ground.ImpactNormal.z < 0.7 then
		if Config.Controlled then Notice("점멸 불가") end
		return false
	end
	S.AttackTarget = false
	Teleport(Ground.ImpactPoint + FVector(0, 0, HalfHeight()))
	FaceTowards(obj.Location + Direction)
	CancelRecall(true)
	S.FlashReadyAt = T + FlashCooldown
	for _, At in ipairs({ From, Feet(obj) }) do
		FX.Flash(At + FVector(0, 0, ChestHeight * 0.7), FX.Gold, 260 * K, 0.25)
		FX.GroundRing(At, FX.Gold, 70 * K, 300 * K, 0.3, 1.0)
	end
	Notice("점멸!")
	return true
end

function C.CancelRecall()
	CancelRecall()
end

-- B 귀환: 8초 동안 제자리에서 기를 모으면 진영으로 돌아간다. 움직이거나 스킬을 쓰거나 맞으면 끊긴다
function C.Recall()
	if S.Dead or S.RecallEnd ~= nil or S.Home == nil then
		return false
	end
	if C.InFountain() then
		if Config.Controlled then Notice("이미 진영입니다") end
		return false
	end
	S.AttackTarget = false
	C.Stop()
	EndSpin()
	ClearAttackTriggers()
	S.Graph:SetBool("Dancing", false)
	S.Graph:SetBool("Recalling", true)
	S.RecallEnd = Now() + RecallDuration
	S.RecallFinishing = false
	S.Graph:SetBool("RecallCancel", false)
	local At = Feet(obj)
	S.RecallRing = FX.Spawn("Plane", At + FVector(0, 0, FX.GroundLift + 3), nil, 280 * K / 100.0, FX.Blue, 0.9, FX.Tex.Ring)
	S.RecallGlow = FX.Spawn("Plane", At + FVector(0, 0, FX.GroundLift + 1), nil, 340 * K / 100.0, FX.Blue, 0.6, FX.Tex.Glow)
	FX.Flash(obj.Location, FX.Blue, 200 * K, 0.3)
	Notice("귀환")
	return true
end

local function UpdateRecall()
	if S.RecallEnd == nil then
		return
	end
	local T = Now()
	if T >= S.RecallEnd then
		local From = Feet(obj)
		CancelRecall(true, true)
		Teleport(S.Home)
		S.HasteUntil = Now() + HasteDuration
		for _, At in ipairs({ From, Feet(obj) }) do
			FX.Flash(At + FVector(0, 0, ChestHeight), FX.Blue, 320 * K, 0.35)
			FX.GroundRing(At, FX.Blue, 120 * K, 420 * K, 0.5, 1.0)
			FX.GroundGlow(At, FX.White, 360 * K, 0.6, 0.8)
		end
		return
	end
	-- 순간이동 직전: 칼을 머리 위로 드는 마무리 모션 (출발 자리에서)
	if T >= S.RecallEnd - RecallFinishTime and not S.RecallFinishing then
		S.RecallFinishing = true
		S.Graph:SetBool("RecallFinish", true)
		-- 귀환 신호를 여기서 끈다. 켜 둔 채면 마무리 모션이 끝나 Idle로 가는 순간 귀환 시작 모션으로 다시 들어가
		-- 도착과 함께 칼을 급하게 내리게 된다. (RecallFinish 전환이 Recalling=false 전환보다 먼저 잡힌다)
		S.Graph:SetBool("Recalling", false)
	end
	-- 진행할수록 발밑 링이 좁아지고 빛이 강해진다. 몸 주위로 파란 빛이 솟는다
	local Progress = 1.0 - (S.RecallEnd - T) / RecallDuration
	local At = Feet(obj)
	if S.RecallRing and S.RecallRing:IsValid() then
		local Size = 280 * K * (1.0 - 0.45 * Progress) * (1.0 + 0.04 * math.sin(T * 10.0)) / 100.0
		S.RecallRing.Location = At + FVector(0, 0, FX.GroundLift + 3)
		S.RecallRing.Rotation = FRotator(0, (T * 90.0) % 360.0, 0)
		S.RecallRing.Scale = FVector(Size, Size, Size)
	end
	if S.RecallGlow and S.RecallGlow:IsValid() then
		S.RecallGlow:SetEffectColor(FX.Blue[1], FX.Blue[2], FX.Blue[3], 0.35 + 0.5 * Progress)
	end
	if T >= (S.NextRecallSpark or 0.0) then
		S.NextRecallSpark = T + 0.15 - 0.08 * Progress
		local Angle = math.random() * math.pi * 2
		local Offset = FVector(math.cos(Angle), math.sin(Angle), 0) * (90 * K)
		FX.Flash(At + Offset + FVector(0, 0, ChestHeight * (0.2 + math.random() * 1.4)), FX.Blue, (40 + 40 * Progress) * K, 0.3)
	end
end

-- 감정표현: "Joke"(농담), "Taunt"(도발), "Laugh"(웃음). 서 있을 때만 나오고 움직이면 끊긴다
function C.Emote(Name)
	if S.Dead then return false end
	CancelRecall(true)
	S.AttackTarget = false
	C.Stop()
	S.Graph:SetBool("Dancing", false)
	for _, Other in ipairs({ "DoJoke", "DoTaunt", "DoLaugh" }) do
		S.Graph:SetBool(Other, false)
	end
	S.Graph:SetBool("Do" .. Name, true)
	S.IdleTime = 0.0
	return true
end

-- 가만히 오래 서 있으면 가끔 다른 대기 모션(idle2/idle3)을 섞는다
local function UpdateIdleVariants(DeltaTime)
	local bIdle = (S.Speed or 0.0) <= 30.0 and not S.Spinning and not S.AttackTarget and S.RecallEnd == nil
		and not S.Graph:GetBool("Dancing", false)
	if not bIdle then
		S.IdleTime = 0.0
		S.Graph:SetBool("Idle2", false)
		S.Graph:SetBool("Idle3", false)
		return
	end
	S.IdleTime = (S.IdleTime or 0.0) + DeltaTime
	S.NextIdleVariant = S.NextIdleVariant or (6.0 + math.random() * 6.0)
	if S.IdleTime >= S.NextIdleVariant then
		S.IdleTime = 0.0
		S.NextIdleVariant = 8.0 + math.random() * 8.0
		S.Graph:SetBool(math.random() < 0.5 and "Idle2" or "Idle3", true)
	end
end

function C.Dance()
	if S.Dead then return end
	CancelRecall()
	S.AttackTarget = false
	C.Stop()
	for _, Name in ipairs({ "DoJoke", "DoTaunt", "DoLaugh" }) do
		S.Graph:SetBool(Name, false)
	end
	S.Graph:SetBool("Dancing", true)
end

---------------------------------------------------------------------------
-- 수명
---------------------------------------------------------------------------
function C.Begin()
	S.AttackFlip=false
	S.AttackWindupUntil=nil
	S.RCastingUntil=nil
	BuildAnimGraph()
	Progress.Init()
	S.CourageStacks=0
	S.PotionUntil=nil
	RefreshStats()
	S.Clock = 0.0
	S.HalfHeight = obj.Location.z - (E.GetGameValue("GarenDemo.GroundZ", -8.0))
	obj.MaxWalkSpeed = MoveSpeed
	S.CurrentMoveSpeed = MoveSpeed
	S.QBuffApplied = false
	S.HP = MaxHP
	S.Dead = false
	E.SetGameValue(Key(Team, "PendingDamage"), 0)
	E.SetGameValue(Key(Team, "PendingBig"), 0)
	E.SetGameValue(Key(Team, "PendingChampionHit"), 0)
	for _, Name in ipairs({"PendingTrueDamage","PendingXP","PendingGold","PendingCS","SilencedUntil","ArmorShredUntil","GrievousUntil"}) do E.SetGameValue(Key(Team,Name),0) end
	S.LastChampionDamagedAt = nil
	E.SetGameValue(Key(Team, "Kills"), 0)
	E.SetGameValue(Key(Team, "Deaths"), 0)
	E.SetGameValue(Key(Team,"KillStreak"),0)
	-- 양쪽 끝 진영에서 출발한다
	S.Home = ResolveHome()
	Teleport(S.Home)
	if S.Home ~= nil then
		local Other = Bases[EnemyTeam]
		FaceTowards(FVector(Other.x, Other.y, obj.Location.z))
	end
	Publish()
end

function C.Reload()
	-- 핫 리로드 때 엔진이 수동 그래프를 비우므로 다시 만든다
	BuildAnimGraph()
	if not S.Ranks then Progress.Init() end
	RefreshStats()
	S.QBuffApplied = nil
	S.HasteApplied = nil
end

function C.Tick(DeltaTime)
	if S.Graph == nil then
		return
	end
	if Turrets.Winner then
		C.StopAttack()
		C.Stop()
		CancelRecall(true)
		EndSpin()
		S.Graph:SetFloat("Speed", 0)
		return
	end
	-- 쿨타임과 공격 주기는 Tick의 dt를 쌓은 게임 시간으로 잰다 (일시정지/TimeDilation과 맞도록)
	S.Clock = (S.Clock or 0.0) + DeltaTime
	local OldMax=MaxHP
	local XP=E.GetGameValue(Key(Team,"PendingXP"),0)
	E.SetGameValue(Key(Team,"PendingXP"),0)
	local Levels=Progress.AddXP(XP)
	local Earned=E.GetGameValue(Key(Team,"PendingGold"),0)
	S.Gold=S.Gold+Earned+(Now()>45 and DeltaTime*2 or 0)
	if Earned>0 and Config.Controlled then FX.FloatText("+"..math.floor(Earned).." G",Feet(obj)+FVector(0,0,HeadHeight+80),80,100,1.2,{1,0.82,0.25}) end
	S.CS=S.CS+E.GetGameValue(Key(Team,"PendingCS"),0)
	E.SetGameValue(Key(Team,"PendingGold"),0)
	E.SetGameValue(Key(Team,"PendingCS"),0)
	if Levels>0 then
		RefreshStats()
		if not S.Dead then S.HP=math.min(MaxHP,S.HP+MaxHP-OldMax) end
		FX.GroundRing(Feet(obj),FX.Gold,100*K,600*K,0.6,1)
		Notice("레벨 "..S.Level.."!")
	end
	TakePendingDamage()
	if S.Dead then
		if Now() >= (S.RespawnAt or 0) then
			RespawnNow()
		end
	else
		local Regen=C.InFountain() and FountainRegen or (Now()-C.LastDamagedAt()>=8 and (0.015+0.086*(S.Level-1)/17)/5 or 0)
		local PotionTime=math.min(DeltaTime,math.max(0,(S.PotionUntil or 0)-(Now()-DeltaTime)))
		local PotionHeal=PotionTime*(S.PotionRate or 0)
		local ItemHeal=(C.Stats.ItemRegen or 0)*DeltaTime
		if Now()<(S.ItemRegenUntil or 0) and C.Stats.HitRegenMax>0 then ItemHeal=ItemHeal+(S.ItemRegenRate or 0)*DeltaTime end
		if Now()<E.GetGameValue(Key(Team,"GrievousUntil"),0) then Regen=Regen*0.6 end
		if Now()<E.GetGameValue(Key(Team,"GrievousUntil"),0) then PotionHeal=PotionHeal*0.6;ItemHeal=ItemHeal*0.6 end
		S.HP=math.min(MaxHP,S.HP+MaxHP*Regen*DeltaTime+PotionHeal+ItemHeal)
		UpdateAttackMove()
		UpdateAttack()
		UpdateE(DeltaTime)
		UpdateRecall()
		UpdateDirectMove(DeltaTime)
		UpdateIdleVariants(DeltaTime)
	end
	UpdateSpeed(DeltaTime)
	UpdateQBuff()
	UpdateW()
	Publish()
end

function C.End()
	CancelRecall(true)
	DestroySpinFX()
	DestroyActor("QAura")
	DestroyActor("WShield")
	DestroyActor("WRing")
end

return C
end
