-- 가렌 데모 공용 값과 이펙트.
-- 이펙트는 빛을 받지 않는 Additive 메시(평면, 구, 검 OBJ)를 잠깐 띄웠다가 페이드한다.
-- 사용법: local FX = Require("Content/Scripts/GarenDemoFX.lua")(Ctx)
--   Ctx = { SpawnMesh = ..., SpawnText = ..., StartCoroutine = ... }는 부르는 스크립트에서 감싼 함수다.
--   엔진은 호출한 함수의 환경으로 주인 액터를 찾으므로, 모듈 안에서 직접 SpawnMesh를 부르면
--   "actor script가 아니다" 오류가 난다. 스크립트마다 따로 만들어 쓴다 (Require 값은 공유되므로).

return function(Ctx)
local FX = {}
local Floating=Require("Content/Scripts/GarenDemoFloatingText.lua")

-- 맵(왕자영요 협곡) 대비 롤과 비슷한 비율이 되도록 가렌과 게임 수치를 키우는 배율.
-- 맵 안 포탑(약 900cm 이상)과 정글 몬스터 크기, 맵 폭(롤 대비 약 2.1배)을 기준으로 잡았다.
FX.Scale = 1.8

local Root = "Content/FX/GarenDemo/"
FX.Tex = {
	Glow = Root .. "FX_Glow.png",
	Ring = Root .. "FX_Ring.png",
	Slash = Root .. "FX_Slash.png",
	Spark = Root .. "FX_Spark.png",
}
FX.SwordMesh = Root .. "FX_Sword.obj"

-- Additive라 1보다 큰 값은 더 밝게 빛난다 (어두운 맵에서도 잘 보이도록)
FX.Gold = { 1.8, 1.35, 0.5 }
FX.White = { 1.7, 1.6, 1.35 }
FX.Red = { 1.8, 0.45, 0.25 }
FX.Green = { 0.5, 1.7, 0.65 }
FX.Blue = { 0.35, 0.85, 1.9 }
FX.Fire = { 1.9, 0.6, 0.12 }

local PlaneSize = 100.0 -- 기본 Plane 메시 한 변 (cm)
-- 맵 표면이 바닥 충돌(Z -8)보다 조금 높은 곳이 많아 바닥 이펙트를 그만큼 띄운다
local GroundLift = 60.0
FX.GroundLift = GroundLift
local Step = 1.0 / 60.0

local function Lerp(A, B, T)
	return A + (B - A) * T
end

local function EaseOut(T)
	return 1.0 - (1.0 - T) * (1.0 - T)
end

-- Mesh: "Plane", "Sphere", 검 OBJ 경로 등. Color = { r, g, b }. Tex는 nil 가능
function FX.Spawn(Mesh, Location, Rotation, Size, Color, Alpha, Tex)
	local Actor = Ctx.SpawnMesh(Mesh, Location, Rotation or FRotator(0, 0, 0), FVector(Size, Size, Size))
	Actor:SetEffectMaterial(Color[1], Color[2], Color[3], Alpha, Tex or "")
	return Actor
end

-- Duration 동안 Update(Actor, T[0..1])를 매 프레임 부르고 끝나면 없앤다
function FX.Animate(Actor, Duration, Update)
	Ctx.StartCoroutine(function()
		local Elapsed = 0.0
		while Elapsed < Duration do
			if not Actor:IsValid() then
				return
			end
			Update(Actor, Elapsed / Duration)
			wait(Step)
			Elapsed = Elapsed + Step
		end
		if Actor:IsValid() then
			Actor:Destroy()
		end
	end)
	return Actor
end

local function Fade(Actor, Color, Alpha)
	Actor:SetEffectColor(Color[1], Color[2], Color[3], Alpha)
end

-- 바닥에 퍼지거나 줄어드는 링 (지름 cm)
function FX.GroundRing(Location, Color, FromDiameter, ToDiameter, Duration, Alpha)
	Alpha = Alpha or 1.0
	local At = Location + FVector(0, 0, GroundLift)
	local Ring = FX.Spawn("Plane", At, nil, FromDiameter / PlaneSize, Color, Alpha, FX.Tex.Ring)
	return FX.Animate(Ring, Duration, function(A, T)
		local S = Lerp(FromDiameter, ToDiameter, EaseOut(T)) / PlaneSize
		A.Scale = FVector(S, S, S)
		Fade(A, Color, Alpha * (1.0 - T))
	end)
end

-- 바닥 빛 번짐
function FX.GroundGlow(Location, Color, Diameter, Duration, Alpha)
	Alpha = Alpha or 1.0
	local Glow = FX.Spawn("Plane", Location + FVector(0, 0, GroundLift - 2), nil, Diameter / PlaneSize, Color, Alpha, FX.Tex.Glow)
	return FX.Animate(Glow, Duration, function(A, T)
		local S = Diameter * Lerp(0.8, 1.15, T) / PlaneSize
		A.Scale = FVector(S, S, S)
		Fade(A, Color, Alpha * (1.0 - T))
	end)
end

-- 공중의 번쩍임 (구 + 스파크 평면)
function FX.Flash(Location, Color, Diameter, Duration)
	local Ball = FX.Spawn("Sphere", Location, nil, Diameter * 0.12 / 100.0, Color, 0.3)
	FX.Animate(Ball, Duration, function(A, T)
		local S = Diameter * Lerp(0.12, 0.3, EaseOut(T)) / 100.0
		A.Scale = FVector(S, S, S)
		Fade(A, Color, 0.3 * (1.0 - T) * (1.0 - T))
	end)
	local Star = FX.Spawn("Plane", Location, FRotator(0, math.random(0, 90), 0), Diameter / PlaneSize, FX.White, 1.0, FX.Tex.Spark)
	FX.Animate(Star, Duration * 0.8, function(A, T)
		local S = Diameter * Lerp(0.6, 1.3, EaseOut(T)) / PlaneSize
		A.Scale = FVector(S, S, S)
		Fade(A, FX.White, 1.0 - T)
	end)
end

-- 불꽃 한 줌: 위로 솟으며 사라지는 주황 구 몇 개 (점화 지속 피해 표시)
function FX.Burn(Location, Size)
	for _ = 1, 3 do
		local Offset = FVector(math.random(-30, 30) * Size / 100.0, math.random(-30, 30) * Size / 100.0, 0)
		local From = Location + Offset
		local Ember = FX.Spawn("Sphere", From, nil, Size * 0.002, FX.Fire, 0.7)
		local Rise = Size * (0.8 + math.random() * 0.6)
		FX.Animate(Ember, 0.45, function(A, T)
			local S = Size * Lerp(0.2, 0.05, T) / 100.0
			A.Scale = FVector(S, S, S * 1.6)
			A.Location = From + FVector(0, 0, Rise * EaseOut(T))
			Fade(A, FX.Fire, 0.7 * (1.0 - T))
		end)
	end
end

-- 수평 베기 궤적. Yaw는 베는 방향(캐릭터가 보는 쪽)
function FX.Slash(Location, Yaw, Diameter, Color, Duration, Flip)
	local Roll = Flip and 180 or 0
	local Slash = FX.Spawn("Plane", Location, FRotator(0, Yaw + 90, Roll), Diameter / PlaneSize, Color, 1.0, FX.Tex.Slash)
	return FX.Animate(Slash, Duration, function(A, T)
		local S = Diameter * Lerp(0.85, 1.1, EaseOut(T)) / PlaneSize
		A.Scale = FVector(S, S, S)
		A.Rotation = FRotator(0, Yaw + 90 + (Flip and -40 or 40) * T, Roll)
		Fade(A, Color, 1.0 - T * T)
	end)
end

-- 피해 숫자 등 떠오르는 글자
function FX.FloatText(Text, Location, Size, Rise, Duration, Color)
	return Floating.Add(Text,Location,Size,Duration,Rise,Color)
end

-- R: 하늘에서 거대한 검이 내려꽂힌다. FallTime 뒤 땅에 닿고 OnImpact를 부른다
function FX.JusticeSword(Target, FallTime, OnImpact)
	local S = FX.Scale
	local Height = 1800 * S
	local SwordScale = 0.75 * S
	local Telegraph = FX.GroundRing(Target, FX.Gold, 520 * S, 260 * S, FallTime, 0.9)
	local Sword = FX.Spawn(FX.SwordMesh, Target + FVector(0, 0, Height), FRotator(0, math.random(0, 180), 0), SwordScale, FX.Gold, 1.0)
	local Pillar = FX.Spawn("Cylinder", Target + FVector(0, 0, Height * 0.5), nil, 1.0, FX.Gold, 0.0)
	Pillar.Scale = FVector(0.5 * S, 0.5 * S, Height / 100.0)
	local Elapsed = 0.0
	Ctx.StartCoroutine(function()
		while Elapsed < FallTime do
			wait(Step)
			Elapsed = Elapsed + Step
			local T = math.min(1.0, Elapsed / FallTime)
			if Sword:IsValid() then
				-- 가속하며 떨어진다. 검 끝(-900*Scale)이 땅에 닿을 때가 T=1
				local Z = Lerp(Height, 900 * SwordScale - 40 * S, T * T)
				Sword.Location = Target + FVector(0, 0, Z)
			end
			if Pillar:IsValid() then
				Fade(Pillar, FX.Gold, 0.12 * T)
			end
		end
		if OnImpact then
			OnImpact()
		end
		FX.GroundRing(Target, FX.Gold, 300 * S, 1100 * S, 0.6, 1.0)
		FX.GroundRing(Target, FX.White, 200 * S, 700 * S, 0.4, 1.0)
		FX.GroundGlow(Target, FX.Gold, 700 * S, 0.8, 1.0)
		FX.Flash(Target + FVector(0, 0, 120 * S), FX.White, 260 * S, 0.25)
		-- 꽂힌 검은 잠시 남았다가 사라진다
		local Hold = 0.0
		while Hold < 0.6 do
			wait(Step)
			Hold = Hold + Step
			local T = Hold / 0.6
			if Sword:IsValid() then Fade(Sword, FX.Gold, 1.0 - T) end
			if Pillar:IsValid() then Fade(Pillar, FX.Gold, 0.12 * (1.0 - T)) end
		end
		if Sword:IsValid() then Sword:Destroy() end
		if Pillar:IsValid() then Pillar:Destroy() end
	end)
	return Telegraph
end

return FX
end
