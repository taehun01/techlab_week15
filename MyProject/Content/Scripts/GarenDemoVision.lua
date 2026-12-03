-- 아군 챔피언/미니언/구조물의 합집합 시야. 미니맵과 대상 선택, 봇이 같은 판정을 쓴다.
-- LineTrace로 벽 뒤를 가린다. 수풀 은신은 이 맵에 별도 수풀 판정 데이터가 없어 포함하지 않는다.
local V = {}
local Wards=Require("Content/Scripts/GarenDemoWards.lua")
local Names={Blue="GarenPlayer",Red="GarenBot"}
local function Distance(A,B) return FVector(A.x-B.x,A.y-B.y,0):Length() end
function V.Init(Engine, Minions, Turrets) V.E,V.M,V.T=Engine,Minions,Turrets; V.Cache={}; V.Stamp=nil end
function V.Clear() V.E,V.M,V.T=nil,nil,nil; V.Cache={} end
function V.Visible(Team, At)
	if not V.E then return true end
	local Stamp=math.floor((V.M.Clock or 0)*10)..":"..Wards.Revision
	if V.Stamp~=Stamp then V.Stamp=Stamp; V.Cache={} end
	local Key=Team..":"..math.floor(At.x/80)..":"..math.floor(At.y/80)
	if V.Cache[Key]~=nil then return V.Cache[Key] end
	local function Sees(From, Radius)
		if Distance(From,At)>Radius then return false end
		-- 바닥·작은 장식과 충돌하지 않도록 챔피언 몸통 높이에서 검사한다.
		local Start=FVector(From.x,From.y,math.max(260,From.z+50))
		local Goal=FVector(At.x,At.y,260)
		local Hit=V.E.LineTrace(Start,Goal,"Visibility")
		return Hit==nil or Distance(Hit.ImpactPoint,Goal)<160
	end
	local Actor=V.E.GetActorByName(Names[Team])
	if Actor and Actor:IsValid() and V.E.GetGameValue("GarenDemo."..Team..".Alive",0)>0.5 and Sees(Actor.Location,1350*1.8) then V.Cache[Key]=true; return true end
	for _, M in ipairs(V.M.List) do if M.Team==Team and V.M.Alive(M) and Sees(M.Actor.Location,850*1.8) then V.Cache[Key]=true; return true end end
	for _, T in ipairs(V.T.List) do if T.Team==Team and V.T.Alive(T) and Sees(T.Location+FVector(0,0,1200),1100*1.8) then V.Cache[Key]=true; return true end end
	for _,Ward in ipairs(Wards.List) do if Ward.Team==Team and Sees(Ward.Location,Wards.Sight) then V.Cache[Key]=true;return true end end
	V.Cache[Key]=false
	return false
end
function V.StructureVisible(Team,Building)
	if Building.Team==Team then return true end
	if V.Visible(Team,Building.Location) then return true end
	-- 건물 중심을 향한 광선은 건물 자체에 막힌다. 외곽의 시야를 검사한다.
	for I=0,7 do
		local Angle=I*math.pi/4
		local Direction=FVector(math.cos(Angle),math.sin(Angle),0)
		local Radius=V.T and V.T.SurfaceRadius(Building,Building.Location+Direction*1000) or Building.Radius or 500
		if V.Visible(Team,Building.Location+Direction*(Radius+100)) then return true end
	end
	return false
end
return V
