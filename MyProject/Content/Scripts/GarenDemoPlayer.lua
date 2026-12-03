-- 가렌 데모: 플레이어 가렌 (롤 방식 조작). 전투 로직은 GarenDemoChampion.lua에 있고, 여기서는 입력과 HUD만 맡는다.
--   우클릭(땅)   : 이동. 맵에 NavMesh가 구워져 있으면 길찾기, 없으면 직선 이동
--   우클릭(적)   : 사거리까지 다가가서 평타 반복
--   Q            : 결정타. 이동 속도 증가 + 다음 평타 강화 (추가 피해)
--   W            : 용기. 2.5초 동안 받는 피해 30% 감소 (파란 보호막)
--   E            : 심판. 3초 동안 회전하며 주변에 지속 피해 (회전 중 이동 가능)
--   R            : 데마시아의 정의. 사거리 안 적에게 하늘에서 검이 떨어진다 (잃은 체력 비례 피해)
--   D            : 점화. 사거리 안 적을 5초 동안 불태운다
--   F            : 점멸. 커서 방향으로 최대 400 거리 순간이동
--   B            : 귀환. 8초 뒤 진영으로 (움직이거나 스킬을 쓰거나 맞으면 끊긴다)
--   H            : 정지,  T : 춤 (이동하면 끊긴다)
--   Ctrl+1~4     : 감정표현 (롤과 같다) 1 농담, 2 도발, 3 춤, 4 웃음
-- W/A/S/D는 원래 엔진의 기본 이동 입력이라, 플레이 중에는 SetIgnoreMoveInput으로 막고 스킬 키로 쓴다.
-- 적 봇 가렌(GarenBot, GarenDemoBot.lua)과 1:1로 싸운다. 죽으면 6초 뒤 진영에서 부활한다.

-- 엔진 함수는 "부른 함수의 환경"으로 주인 액터를 찾는다. 모듈에는 이 스크립트 환경(_ENV)에 묶인 함수를 넘긴다.
local Engine = setmetatable({}, { __index = function(T, Name)
	local Fn = function(...) return _ENV[Name](...) end
	rawset(T, Name, Fn)
	return Fn
end })

local S = script_state
local C = Require("Content/Scripts/GarenDemoChampion.lua")(Engine, obj, S, {
	Team = "Blue",
	Enemy = "GarenBot",
	Title = "가렌",
	Controlled = true,
})
-- 새 HUD 에셋을 사용한다. 초기 생성본의 잘못된 위치 값을 담은 에디터 캐시와 분리한다.
local HUD = Require("Content/Scripts/GarenDemoHUD.lua")(Engine)
local FX = Require("Content/Scripts/GarenDemoFX.lua")(Engine)
-- 대포 미니언은 플레이어 스크립트가 돌린다 (스폰 | 이동 | 공격). 봇은 같은 표를 읽기만 한다
local Minions = Require("Content/Scripts/GarenDemoMinions.lua")
local Turrets = Require("Content/Scripts/GarenDemoTurrets.lua")
local Controls=Require("Content/Scripts/GarenDemoControls.lua")
local Vision=Require("Content/Scripts/GarenDemoVision.lua")
local Shop=Require("Content/Scripts/GarenDemoShop.lua")
local Camera=Require("Content/Scripts/GarenDemoCamera.lua")
local Floating=Require("Content/Scripts/GarenDemoFloatingText.lua")
local Wards=Require("Content/Scripts/GarenDemoWards.lua")
local ItemKeys={"1","2","3","5","6","7"}

local TraceDistance = 200000.0
local K = FX.Scale

---------------------------------------------------------------------------
-- 입력
---------------------------------------------------------------------------
local function EnableClickInput()
	local CaptureMode = GetMouseCaptureMode()
	if CaptureMode == nil then
		return false
	end
	local WorldClickWasEnabled = IsWorldClickEnabled()
	if not SetWorldClickEnabled(true) then
		return false
	end
	if not SetMouseCaptureMode("NoCapture") then
		SetWorldClickEnabled(WorldClickWasEnabled)
		return false
	end
	S.PreviousCaptureMode = CaptureMode
	S.PreviousWorldClick = WorldClickWasEnabled
	SetIgnoreLookInput(true)
	-- W/D를 스킬 키로 쓰기 위해 엔진의 WASD 이동을 막는다 (EndPlay에서 푼다)
	SetIgnoreMoveInput(true)
	return true
end

local function FlatDistance(A, B)
	return FVector(A.x - B.x, A.y - B.y, 0.0):Length()
end

local function HandleRightClick()
	local X, Y = ConsumeCursorClick()
	if X == nil or Y == nil or C.IsDead() then
		return
	end
	if S.ShopOpen then
		local DX,DY,W=Controls.Screen(S,Engine,X,Y)
		if DX then Shop.Click(S,C,DX,DY,W,true) end
		return
	end
	if S.SettingsOpen then return end
	if S.AimAction then S.AimAction=nil; return end
	local MapGoal,OnMap=Controls.MapToWorld(Engine,X,Y)
	if OnMap then
		if MapGoal then
			C.StopAttack()
			if IsKeyDown("shift") then C.AttackMove(MapGoal,S.AttackOnCursor) else C.MoveToPoint(MapGoal) end
		end
		return
	end
	local DX,DY,DW=Controls.Screen(S,Engine,X,Y)
	if DX and DX>=DW/2-500 and DX<=DW/2+500 and DY>=1080-210 then return end
	local Origin, Direction = ScreenToWorldRay(X, Y)
	if Origin == nil or Direction == nil then
		return
	end
	local Hit = LineTrace(Origin, Origin + Direction * TraceDistance, "Visibility", obj)
	if Hit == nil then
		return
	end
	if IsKeyDown("shift") then C.AttackMove(Hit.ImpactPoint,S.AttackOnCursor); return end
	C.StopAttack()
	local Turret = C.PickTurretRay(Origin, Direction, Hit) or C.PickTurret(Hit.ImpactPoint)
	if Turret then
		C.AttackTurret(Turret)
		FX.GroundRing(Turret.Location, FX.Red, 900, 780, 0.35, 1)
		return
	end

	-- 캐릭터 캡슐은 Visibility 트레이스를 무시하므로, 찍은 바닥이 적 발밑 근처면 적을 찍은 것으로 본다
	local Target = C.Enemy()
	local bOnEnemy = Target ~= nil and ((Hit.Actor ~= nil and Hit.Actor == Target) or FlatDistance(Hit.ImpactPoint, Target.Location) < 130.0 * K)
	if bOnEnemy and C.VisibleEnemy() then
		C.AttackEnemy()
		FX.GroundRing(C.Feet(Target), FX.Red, 260 * K, 150 * K, 0.35, 1.0)
		return
	end
	-- 적 미니언 근처를 찍으면 미니언을 공격한다
	local Minion = C.PickMinion(Hit.ImpactPoint, 160.0 * K)
	if Minion then
		C.AttackMinion(Minion)
		FX.GroundRing(Minion.Actor.Location, FX.Red, 220 * K, 120 * K, 0.35, 1.0)
		return
	end

	if Hit.ImpactNormal.z <= 0.0 then
		return
	end
	C.StopAttack()
	-- 롤의 초록색 이동 표시
	FX.GroundRing(Hit.ImpactPoint, FX.Green, 150 * K, 40 * K, 0.35, 1.0)
	C.MoveToPoint(Hit.ImpactPoint)
end

-- 커서 방향 (캐릭터 발 높이의 수평면과 커서 광선의 교점). 화면 밖이면 nil
local function CursorDirection()
	local X, Y = GetMousePosition()
	local Width, Height = GetViewportSize()
	if X == nil or Y == nil or X < 0 or Y < 0 or X >= Width or Y >= Height then
		return nil
	end
	local Origin, Ray = ScreenToWorldRay(X, Y)
	if Origin == nil or Ray == nil or math.abs(Ray.z) < 0.0001 then
		return nil
	end
	local From = C.Feet()
	local T = (From.z - Origin.z) / Ray.z
	if T <= 0 then
		return nil
	end
	local Point = Origin + Ray * T
	local Offset = FVector(Point.x - From.x, Point.y - From.y, 0.0)
	local Distance = Offset:Length()
	if Distance < 1.0 then
		return nil
	end
	return Offset / Distance, Distance
end

local function BeginWardAim()
	if Wards.Charges<=0 then Floating.Announce("와드가 아직 충전되지 않았습니다.",1.5);return end
	S.AimAction="Ward"
end

local function HandleKeys()
	if S.ShopOpen and S.ShopSearching then
		if IsKeyPressed("escape") then S.ShopSearching=false else Shop.Keys(S,C,Engine) end
		return
	end
	-- PIE에서는 에디터가 ESC를 먼저 소비하므로 O로도 설정을 열고 닫는다.
	if IsKeyPressed("escape") or IsKeyPressed("O") then
		if S.ShopOpen then S.ShopOpen=false
		elseif S.AimAction then S.AimAction=nil
		else S.SettingsOpen=not S.SettingsOpen end
		S.Rebinding=nil
		S.HUDNextUpdate=nil
		return
	end
	if S.SettingsOpen then
		if S.Rebinding then
			for Code=65,90 do
				local Key=string.char(Code)
				if IsKeyPressed(Key) then Controls.Rebind(S,S.Rebinding,Key); S.Rebinding=nil; S.HUDNextUpdate=nil; break end
			end
		end
		return
	end
	if S.ShopOpen then
		Shop.Keys(S,C,Engine)
		return
	end
	if IsKeyPressed("space") then Camera.Toggle(S,obj) end
	if C.IsDead() then
		return
	end
	for Index,Key in ipairs(ItemKeys) do if IsKeyPressed(Key) and not IsKeyDown("ctrl") then C.UseItem(Index) end end
	if IsKeyPressed("4") and not IsKeyDown("ctrl") then BeginWardAim() end
	-- Ctrl+숫자: 감정표현. Ctrl을 누른 동안에는 스킬 키를 받지 않는다
	if IsKeyDown("ctrl") then
		for _,Key in ipairs({"Q","W","E","R"}) do if IsKeyPressed(S.Keys[Key]) then C.Learn(Key) end end
		if IsKeyPressed("1") then C.Emote("Joke") end
		if IsKeyPressed("2") then C.Emote("Taunt") end
		if IsKeyPressed("3") then C.Dance() end
		if IsKeyPressed("4") then C.Emote("Laugh") end
		return
	end
	for _,Key in ipairs({"Q","W","E","R","D"}) do
		if IsKeyPressed(S.Keys[Key]) then
			if not S.QuickCast then S.AimAction=Key
			elseif Key=="D" then C.CastIgnite()
			else C["Cast"..Key]() end
		end
	end
	if IsKeyPressed(S.Keys.F) then
		if not S.QuickCast then S.AimAction="F"; return end
		local Direction, Distance = CursorDirection()
		if Direction then
			C.CastFlash(Direction, Distance)
		end
	end
	if IsKeyPressed(S.Keys.Stop) then
		C.StopAttack()
		C.Stop()
		S.AimAction=nil
	end
	if IsKeyPressed(S.Keys.Attack) then S.AimAction="Attack" end
	if IsKeyPressed("T") then
		local Bound=false
		for _,Key in pairs(S.Keys) do if Key=="T" then Bound=true end end
		if not Bound then C.Dance() end
	end
	if IsKeyPressed(S.Keys.Recall) then
		C.Recall()
	end
end

local function HandleLeftClick()
	if not IsLeftMouseButtonPressed() then return end
	local X,Y=GetMousePosition()
	if not X or not Y then return end
	local DX,DY,W=Controls.Screen(S,Engine,X,Y)
	if not DX then return end
	local PX,PY=W/2-350,300
	if S.SettingsOpen then
		if DX>=PX+24 and DX<=PX+676 then
			local Row=math.floor((DY-PY-85)/28)
			if DY>=PY+85 and Row>=0 and Row<#Controls.Order then S.Rebinding=Controls.Order[Row+1]
			elseif DY>=PY+378 and DY<=PY+408 then S.QuickCast=not S.QuickCast
			elseif DY>=PY+416 and DY<=PY+446 then S.AttackOnCursor=not S.AttackOnCursor end
		end
		S.HUDNextUpdate=nil
		return
	end
	local HUDX,HUDY=W/2-500,1080-180
	if Shop.HitGold(DX,DY,W) then
		S.ShopOpen=true
		S.AimAction=nil
		S.HUDNextUpdate=nil
		C.StopAttack()
		C.Stop()
		return
	end
	if S.ShopOpen then
		Shop.Click(S,C,DX,DY,W,false)
		return
	end
	local CameraGoal,OnCameraMap=Controls.MapToWorld(Engine,X,Y)
	if OnCameraMap then
		if CameraGoal then Camera.Focus(S,CameraGoal,obj) end
		return
	end
	if C.IsDead() then return end
	for Slot=0,5 do
		local IX,IY=HUDX+740+(Slot%3)*55,HUDY+23+math.floor(Slot/3)*55
		if DX>=IX and DX<=IX+47 and DY>=IY and DY<=IY+47 then C.UseItem(Slot+1); return end
	end
	for Index,Key in ipairs({"Q","W","E","R"}) do
		local SX=HUDX+320+(Index-1)*69
		if DX>=SX and DX<=SX+64 and DY>=HUDY-26 and DY<=HUDY+97 then
			if C.CanLearn(Key) then C.Learn(Key) end
			return
		end
	end
	if DX>=HUDX+905 and DX<=HUDX+952 and DY>=HUDY+78 and DY<=HUDY+125 then S.AimAction=nil;C.Recall();return end
	if DX>=HUDX+905 and DX<=HUDX+952 and DY>=HUDY+23 and DY<=HUDY+70 then BeginWardAim();return end
	if DX>=HUDX and DX<=HUDX+1000 and DY>=HUDY then return end
	local Action=S.AimAction
	if not Action then return end
	if Action~="Ward" then S.AimAction=nil end
	if Action=="F" then
		local Direction,Distance=CursorDirection()
		if Direction then C.CastFlash(Direction,Distance) end
	elseif Action=="D" then C.CastIgnite()
	elseif Action=="Attack" or Action=="Ward" then
		local Origin,Direction=ScreenToWorldRay(X,Y)
		if Origin and Direction then
			local Hit=LineTrace(Origin,Origin+Direction*TraceDistance,"Visibility",obj)
			if Hit then
				if Action=="Ward" then
					if Hit.ImpactNormal.z<0.7 then Floating.Announce("이 위치에는 설치할 수 없습니다.",1.2)
					else
						local Ok,Reason=Wards.Place(obj,Hit.ImpactPoint)
						if Ok then S.AimAction=nil else Floating.Announce(Reason,1.2) end
					end
				else C.AttackMove(Hit.ImpactPoint,S.AttackOnCursor) end
			end
		end
	else C["Cast"..Action]() end
end

local function UpdateWardPreview()
	if C.IsDead() then if S.AimAction=="Ward" then S.AimAction=nil end;Wards.HidePreview();return end
	if S.AimAction~="Ward" or S.ShopOpen or S.SettingsOpen or Turrets.Winner then Wards.HidePreview();return end
	local X,Y=GetMousePosition()
	if not X or not Y then Wards.Preview(obj,nil,false);return end
	local Origin,Direction=ScreenToWorldRay(X,Y)
	local Hit=Origin and Direction and LineTrace(Origin,Origin+Direction*TraceDistance,"Visibility",obj)
	Wards.Preview(obj,Hit and Hit.ImpactPoint,Hit~=nil and Hit.ImpactNormal.z>=0.7)
end

---------------------------------------------------------------------------
-- 엔진 콜백
---------------------------------------------------------------------------
function BeginPlay()
	Floating.Clear()
	Controls.Init(S)
	Shop.Init(S)
	C.Begin()
	Minions.Init(Engine)
	Turrets.Init(Engine, Minions)
	Wards.Init(Engine)
	Vision.Init(Engine,Minions,Turrets)
	Camera.Init(Engine,S,obj)
	if not IsPlayerControlled() then
		print("[GarenDemo] GarenPlayer가 빙의되지 않았습니다. AutoPossessPlayer가 Player0인지 확인하세요.")
		return
	end
	EnableClickInput()
	HUD.Create(S)
	HUD.Update(S, C)
end

function OnReload()
	Controls.Init(S)
	C.Reload()
	Camera.Init(Engine,S,obj)
	if IsPlayerControlled() then
		HUD.Create(S)
	end
end

function Tick(DeltaTime)
	if S.Graph == nil or not IsPlayerControlled() then
		return
	end
	if S.PreviousCaptureMode == nil and not EnableClickInput() then
		return
	end
	if not Turrets.Winner then
		HandleLeftClick()
		HandleRightClick()
		HandleKeys()
	end
	C.Tick(DeltaTime)
	Minions.Tick(DeltaTime)
	Turrets.Tick(DeltaTime)
	if not Turrets.Winner then Wards.Tick(DeltaTime) end
	Camera.Tick(Engine,S,obj,DeltaTime)
	UpdateWardPreview()
	Floating.Tick(DeltaTime)
	HUD.UpdateWorld(S, C, obj, Minions, DeltaTime)
	HUD.Update(S, C)
end

function EndPlay()
	Camera.End(S)
	Wards.Clear()
	Floating.Clear()
	Vision.Clear()
	Turrets.Clear()
	Minions.Clear()
	Minions.E = nil
	HUD.Destroy(S)
	C.End()
	if S.PreviousCaptureMode == nil then
		return
	end
	SetIgnoreMoveInput(false)
	SetIgnoreLookInput(false)
	SetWorldClickEnabled(S.PreviousWorldClick)
	SetMouseCaptureMode(S.PreviousCaptureMode)
	S.PreviousCaptureMode = nil
	S.PreviousWorldClick = nil
end
