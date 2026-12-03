-- 가렌 데모: 허수아비 가렌
-- 플레이어가 GarenDemo.PendingDamage에 쌓은 피해를 매 프레임 받아 체력을 깎는다.
-- 체력이 0이 되면 쓰러지고, 잠시 뒤 부활 애니메이션과 함께 체력이 다시 찬다.
-- 머리 위 글자로 체력을 보여 주고, 받은 피해는 떠오르는 숫자로 띄운다.

local AnimRoot = "Content/FBX/Garen/Garen_Garen_"
local MaxHP = 1000
local RespawnDelay = 4.0
-- 이펙트 모듈. 스폰/코루틴 함수는 이 스크립트 환경에서 감싸서 넘긴다 (주인 액터를 찾기 위해)
local FX = Require("Content/Scripts/GarenDemoFX.lua")({
	SpawnMesh = function(...) return SpawnMesh(...) end,
	SpawnText = function(...) return SpawnText(...) end,
	StartCoroutine = function(Fn) return StartCoroutine(Fn) end,
})
local K = FX.Scale
-- 캡슐 중심 기준 머리 위 (가렌 키 약 245 x 배율)
local HeadOffset = FVector(0, 0, 160 * K)

local S = script_state

local function Anim(Name)
	return AnimRoot .. Name .. "_anm.anim.bin"
end

local function BuildAnimGraph()
	local G = obj:CreateAnimGraph()
	local function Player(Name, Options)
		local Seq = G:LoadSequence(Anim(Name))
		if not Seq then
			error("[GarenDemo] animation not found: " .. Anim(Name))
		end
		return G:SequencePlayer(Seq, Options)
	end

	local SM = G:StateMachine()
	local Idle = SM:AddState("Idle", Player("garen_2013_idle2", { Loop = true }))
	local Death = SM:AddState("Death", Player("garen_2013_death"))
	local Respawn = SM:AddState("Respawn", Player("garen_2013_respawn"), { OnEnter = { Bool = "Respawn", Value = false } })
	local Taunt = SM:AddState("Taunt", Player("garen_2013_taunt"), { OnEnter = { Bool = "Taunt", Value = false } })

	SM:AddTransition(Idle, Death, { Bool = "Dead" }, { Crossfade = 0.1, Priority = 5 })
	SM:AddTransition(Taunt, Death, { Bool = "Dead" }, { Crossfade = 0.1, Priority = 5 })
	SM:AddTransition(Death, Respawn, { Bool = "Respawn" }, { Crossfade = 0.1 })
	SM:AddTransition(Respawn, Idle, { Finished = true }, { Crossfade = 0.2 })
	SM:AddTransition(Idle, Taunt, { Bool = "Taunt" }, { Crossfade = 0.2 })
	SM:AddTransition(Taunt, Idle, { Finished = true }, { Crossfade = 0.2 })

	SM:SetInitialState(Idle)
	G:SetRoot(SM)
	S.Graph = G
end

local function HPText()
	return string.format("허수아비  %d / %d", math.max(0, math.floor(S.HP)), MaxHP)
end

local function PublishState()
	SetGameValue("GarenDemo.DummyHP", S.HP)
	SetGameValue("GarenDemo.DummyMaxHP", MaxHP)
	SetGameValue("GarenDemo.DummyAlive", S.Dead and 0 or 1)
	SetGameValue("GarenDemo.TotalDamage", S.TotalDamage or 0)
end

local function DamageNumber(Amount, bCrit)
	local Jitter = 40 * K
	local Base = obj.Location + HeadOffset + FVector(math.random(-Jitter, Jitter), math.random(-Jitter, Jitter), 20 * K)
	local Text = bCrit and (tostring(Amount) .. "!") or tostring(Amount)
	FX.FloatText(Text, Base, (bCrit and 90 or 64) * K, 90 * K, 0.8)
end

local function Die()
	S.Dead = true
	S.Graph:SetBool("Dead", true)
	PublishState()
	StartCoroutine(function()
		wait(RespawnDelay)
		S.HP = MaxHP
		S.Dead = false
		S.Graph:SetBool("Dead", false)
		S.Graph:SetBool("Respawn", true)
		PublishState()
		-- 부활: 발밑에서 퍼지는 빛
		local Feet = obj.Location - FVector(0, 0, 125 * K)
		FX.GroundGlow(Feet, FX.Gold, 360 * K, 0.8, 0.9)
		FX.GroundRing(Feet, FX.White, 60 * K, 320 * K, 0.5, 1.0)
		if S.Label and S.Label:IsValid() then
			S.Label:SetText(HPText())
		end
	end)
end

function BeginPlay()
	BuildAnimGraph()
	S.HP = MaxHP
	S.Dead = false
	S.Clock = 0.0
	S.TotalDamage = 0
	S.NextTaunt = 8.0
	SetGameValue("GarenDemo.PendingDamage", 0)
	SetGameValue("GarenDemo.PendingCrit", 0)
	PublishState()
	S.Label = SpawnText(HPText(), obj.Location + HeadOffset, 55 * K)
end

function OnReload()
	BuildAnimGraph()
	if S.Dead then
		S.Graph:SetBool("Dead", true)
	end
end

function Tick(DeltaTime)
	if S.Graph == nil then
		return
	end
	S.Clock = (S.Clock or 0.0) + DeltaTime

	if S.Label and S.Label:IsValid() then
		S.Label.Location = obj.Location + HeadOffset
	end

	local Pending = GetGameValue("GarenDemo.PendingDamage", 0)
	if Pending > 0 then
		local bCrit = GetGameValue("GarenDemo.PendingCrit", 0) > 0.5
		SetGameValue("GarenDemo.PendingDamage", 0)
		SetGameValue("GarenDemo.PendingCrit", 0)
		if not S.Dead then
			S.TotalDamage = (S.TotalDamage or 0) + math.min(Pending, S.HP)
			S.HP = S.HP - Pending
			S.LastHitTime = S.Clock
			DamageNumber(math.floor(Pending), bCrit)
			if S.HP <= 0 then
				S.HP = 0
				Die()
			end
			PublishState()
			if S.Label and S.Label:IsValid() then
				S.Label:SetText(HPText())
			end
		end
	end

	-- 한동안 안 맞으면 가끔 도발한다
	local Now = S.Clock
	if not S.Dead and Now >= S.NextTaunt then
		S.NextTaunt = Now + 10.0
		if Now - (S.LastHitTime or -100) > 5.0 then
			S.Graph:SetBool("Taunt", true)
		end
	end
end

function EndPlay()
	if S.Label and S.Label:IsValid() then
		S.Label:Destroy()
	end
	S.Label = nil
end
