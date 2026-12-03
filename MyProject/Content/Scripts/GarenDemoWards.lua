-- 노란 와드: 설치, 시야, 수명, 충전, 조준 표시를 Lua로 관리한다.
local W={List={},Clock=0,Charges=2,ReadyAt=0,Revision=0}
W.Range=600*1.8
W.Sight=900*1.8
W.Duration=90
W.Recharge=90
W.MaxCharges=2
W.MaxActive=3
local function Distance(A,B) return FVector(A.x-B.x,A.y-B.y,0):Length() end
local function Destroy(Actor) if Actor and Actor:IsValid() then Actor:Destroy() end end
local function Remove(Ward)
	Destroy(Ward.Actor)
	for _,Part in ipairs(Ward.Parts or {}) do Destroy(Part) end
end
function W.HidePreview()
	Destroy(W.PreviewRange);Destroy(W.PreviewSight);Destroy(W.PreviewEye)
	W.PreviewRange,W.PreviewSight,W.PreviewEye=nil,nil,nil
end
function W.Clear()
	W.HidePreview()
	for _,Ward in ipairs(W.List) do Remove(Ward) end
	W.List={};W.Clock=0;W.Charges=2;W.ReadyAt=0;W.E=nil
	W.Revision=W.Revision+1
end
function W.Init(E) W.Clear();W.E=E;W.FX=Require("Content/Scripts/GarenDemoFX.lua")(E) end
function W.Validate(Owner,At)
	if not W.E or not Owner or not Owner:IsValid() then return false,"와드를 사용할 수 없습니다." end
	if W.E.GetGameValue("GarenDemo.Blue.Alive",1)<0.5 or W.E.GetGameValue("GarenDemo.Winner",0)>0 then return false,"지금은 사용할 수 없습니다." end
	if W.Charges<=0 then return false,"와드가 아직 충전되지 않았습니다." end
	if not At then return false,"설치할 지점을 선택하세요." end
	if Distance(Owner.Location,At)>W.Range then return false,"사거리가 닿지 않습니다." end
	local Status,Points=W.E.FindNavPath(At,120,250)
	if Status~="NoNavigationData" then
		local Last=Points and Points[#Points]
		if not Last or Distance(Last,At)>120 or math.abs(Last.z-At.z)>250 then return false,"이 위치에는 설치할 수 없습니다." end
		At=Last
	end
	return true,At
end
function W.Place(Owner,At)
	local Ok,Ground=W.Validate(Owner,At)
	if not Ok then return false,Ground end
	local FX=W.FX
	local Eye=FX.Spawn("Sphere",Ground+FVector(0,0,160),nil,0.42,FX.Gold,0.95)
	local Stem=FX.Spawn("Cylinder",Ground+FVector(0,0,75),nil,0.3,FX.Gold,0.85)
	Stem.Scale=FVector(0.18,0.18,0.8)
	local Ring=FX.Spawn("Plane",Ground+FVector(0,0,FX.GroundLift),nil,2.2,FX.Gold,0.8,FX.Tex.Ring)
	local WasFull=W.Charges==W.MaxCharges
	W.Charges=W.Charges-1
	if WasFull or W.ReadyAt<=W.Clock then W.ReadyAt=W.Clock+W.Recharge end
	if #W.List>=W.MaxActive then Remove(table.remove(W.List,1)) end
	W.List[#W.List+1]={Team="Blue",Location=Ground,Expires=W.Clock+W.Duration,Actor=Eye,Parts={Stem,Ring}}
	W.Revision=W.Revision+1
	W.HidePreview()
	return true
end
function W.Preview(Owner,At,GroundValid)
	if not W.E then return end
	local FX=W.FX
	local Ok,Ground=W.Validate(Owner,At)
	Ok=Ok and GroundValid
	local Color=Ok and FX.Green or FX.Red
	local Feet=Owner.Location-FVector(0,0,227)
	if not W.PreviewRange or not W.PreviewRange:IsValid() then
		W.PreviewRange=FX.Spawn("Plane",Feet+FVector(0,0,FX.GroundLift),nil,W.Range*2/100,FX.Green,0.4,FX.Tex.Ring)
	end
	W.PreviewRange.Location=Feet+FVector(0,0,FX.GroundLift)
	if not At then Destroy(W.PreviewEye);Destroy(W.PreviewSight);W.PreviewEye,W.PreviewSight=nil,nil;return end
	local Point=Ok and Ground or At
	if not W.PreviewEye or not W.PreviewEye:IsValid() then W.PreviewEye=FX.Spawn("Sphere",Point,nil,0.42,Color,0.5) end
	if not W.PreviewSight or not W.PreviewSight:IsValid() then W.PreviewSight=FX.Spawn("Plane",Point,nil,W.Sight*2/100,Color,0.25,FX.Tex.Ring) end
	W.PreviewEye.Location=Point+FVector(0,0,160)
	W.PreviewSight.Location=Point+FVector(0,0,FX.GroundLift)
	W.PreviewEye:SetEffectColor(Color[1],Color[2],Color[3],0.5)
	W.PreviewSight:SetEffectColor(Color[1],Color[2],Color[3],0.25)
end
function W.Tick(dt)
	W.Clock=W.Clock+math.max(0,dt)
	while W.Charges<W.MaxCharges and W.Clock>=W.ReadyAt do W.Charges=W.Charges+1;W.ReadyAt=W.ReadyAt+W.Recharge end
	for I=#W.List,1,-1 do
		local Ward=W.List[I]
		if W.Clock>=Ward.Expires or not Ward.Actor:IsValid() then
			Remove(Ward);table.remove(W.List,I);W.Revision=W.Revision+1
		else Ward.Actor:SetEffectColor(1.8,1.35,0.5,0.65+0.3*math.sin(W.Clock*3)) end
	end
end
return W
