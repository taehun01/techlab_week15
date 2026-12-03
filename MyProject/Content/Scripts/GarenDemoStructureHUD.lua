-- 건물 체력은 숫자 없이 화면을 향하는 막대로 표시한다. 별도 위젯으로 기존 HUD 캐시와 분리한다.
return function(E)
local H={}
local T=Require("Content/Scripts/GarenDemoTurrets.lua")
local V=Require("Content/Scripts/GarenDemoVision.lua")
local FX=Require("Content/Scripts/GarenDemoFX.lua")(E)
local function RemoveRing(S)
	if S.TurretDangerRing and S.TurretDangerRing:IsValid() then S.TurretDangerRing:Destroy() end
	S.TurretDangerRing=nil;S.DangerTower=nil
end
function H.Destroy(S)
	RemoveRing(S)
	if S.StructureWidget and S.StructureWidget:IsValid() then S.StructureWidget:Destroy() end
	S.StructureWidget=nil;S.StructureRefs=nil
end
function H.Create(S)
	H.Destroy(S)
	S.StructureWidget=E.CreateWidget("Content/UI/GarenDemo/GarenDemoStructures.widget")
	S.StructureRefs={}
	if S.StructureWidget then S.StructureWidget:AddToViewport(19)
	else print("[GarenDemo] 건물 체력바 위젯을 불러오지 못했습니다.") end
end
local function Ref(S,Name)
	local Item=S.StructureRefs[Name]
	if not Item then Item=S.StructureWidget:Find(Name);S.StructureRefs[Name]=Item end
	return Item
end
function H.Update(S)
	local Attacker=not T.Winner and T.TargetingChampion("Blue") or nil
	if Attacker~=S.DangerTower then
		RemoveRing(S)
		if Attacker then
			S.DangerTower=Attacker
			S.TurretDangerRing=FX.Spawn("Plane",Attacker.Location+FVector(0,0,FX.GroundLift+12),nil,T.Range*2/100,FX.Red,0.55,FX.Tex.Ring)
		end
	end
	if not S.StructureWidget or not S.StructureWidget:IsValid() then return end
	local W,H=E.GetViewportSize();local DW=W/(H/1080)
	for Index=0,19 do
		local Tower=T.List[Index+1]
		local X,Y
		if Tower and T.Alive(Tower) then
			X,Y=E.WorldToHUD(FVector(Tower.Location.x,Tower.Location.y,Tower.Height+160))
			if not X or not Y or Y<12 or Y>1060 then
				X,Y=E.WorldToHUD(FVector(Tower.Location.x,Tower.Location.y,Tower.Height*0.65+120))
			end
			if X and Y and Y<12 then Y=20 end
			if X and Y and X>=-80 and X<=DW+80 and Y>=0 and Y<=1080 and not V.StructureVisible("Blue",Tower) then X,Y=nil,nil end
		end
		local Bar=Ref(S,"SBar"..Index)
		if X and Y and X>=-80 and X<=DW+80 and Y>=0 and Y<=1080 then
			Bar:SetPosition(X-80,Y-8)
			local Fill=Ref(S,"SBar"..Index.."Fill")
			Fill:SetPercent(Tower.HP/Tower.MaxHP)
			if not T.Attackable(Tower) then Fill:SetColor(0.46,0.49,0.52)
			elseif Tower.Team=="Blue" then Fill:SetColor(0.25,0.6,0.95)
			else Fill:SetColor(0.9,0.22,0.17) end
		else Bar:SetPosition(-1000,-1000) end
	end
end
return H
end
