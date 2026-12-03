-- FindNavPath는 호출 스크립트의 캐릭터 발밑에서 시작한다.
-- 숨겨진 ACharacter의 스크립트가 조회 함수를 등록하므로 플레이어를 옮기지 않는다.
local N={}
function N.Register(Query) N.Query=Query end
function N.Unregister(Query) if N.Query==Query then N.Query=nil end end
function N.Find(From,Goal)
	if not N.Query then return "NotReady",nil end
	return N.Query(From,Goal)
end
local function Radius(Minion) return Minion.CrowdRadius or (Minion.Kind=="Siege" and 90 or 65) end
-- 이동 선분과 주변 미니언의 간격을 검사한다. 옆으로 좌표를 밀어 내비메시 밖으로 보내지 않는다.
function N.Clearance(Minion,From,To,Peers)
	local Delta=FVector(To.x-From.x,To.y-From.y,0)
	local Length=Delta:Length()
	if Length<0.001 then return Length end
	local Dir=Delta/Length
	local Allowed=Length
	for _,Other in ipairs(Peers or {}) do
		if Other~=Minion and not Other.Dead and Other.Actor and Other.Actor:IsValid() then
			local D=FVector(Other.Actor.Location.x-From.x,Other.Actor.Location.y-From.y,0)
			local Gap=Radius(Minion)+Radius(Other)+12
			local Along=D.x*Dir.x+D.y*Dir.y
			local Square=D.x*D.x+D.y*D.y
			if Square<Gap*Gap-0.01 then
				-- 기존에 겹친 개체는 서로 멀어지는 방향으로만 빠져나온다.
				if Along>0.001 then Allowed=0 end
			elseif Along>0 then
				local Across=math.max(0,Square-Along*Along)
				if Across<Gap*Gap then Allowed=math.min(Allowed,math.max(0,Along-math.sqrt(Gap*Gap-Across)-2)) end
			end
		end
	end
	return Allowed
end
local function Bypass(Minion,Direction,Peers,Now)
	if Now<(Minion.CrowdRetryAt or 0) then return false end
	if N.CrowdStamp~=Now then N.CrowdStamp=Now;N.CrowdQueries=0 end
	if N.CrowdQueries>=2 then return false end
	Minion.CrowdRetryAt=Now+0.75
	local At=Minion.Actor.Location
	local Side=FVector(-Direction.y,Direction.x,0)
	local Gap=Radius(Minion)*2+35
	for _,Sign in ipairs({1,-1}) do
		if N.CrowdQueries>=2 then break end
		N.CrowdQueries=N.CrowdQueries+1
		local Goal=At+Side*(Gap*1.7*Sign)-Direction*(Gap*0.25)
		local Status,Path=N.Find(At,Goal)
		local function Distance(A,B)return FVector(A.x-B.x,A.y-B.y,0):Length()end
		if Status=="Success" and Path and #Path>1 and Distance(Path[1],At)<25 and Distance(Path[#Path],Goal)<50 then
			local Safe,Length,From=true,0,At
			for _,Point in ipairs(Path) do
				local Segment=Distance(From,Point)
				if N.Clearance(Minion,From,Point,Peers)<Segment-0.1 then Safe=false;break end
				Length=Length+Segment;From=Point
			end
			if Safe and Length<Gap*3.5 then
				Minion.NavPath,Minion.NavIndex=Path,1
				Minion.NavStatus="CrowdBypass";Minion.NavReached=false
				Minion.CrowdBlockedFor=0
				return true
			end
		end
	end
	return false
end
function N.Stop(Minion)
	Minion.NavPath,Minion.NavIndex,Minion.NavGoal=nil,nil,nil
	Minion.NavRetryAt=nil
	Minion.NavReached=nil;Minion.NavProjectedGoal=nil
	Minion.CrowdBlockedFor=0
end
function N.Move(Minion,Goal,dt,Now,Speed,Peers)
	if dt<=0 then return 0 end
	local function Distance(A,B) return FVector(A.x-B.x,A.y-B.y,0):Length() end
	local Actor=Minion.Actor
	local GoalMoved=Minion.NavGoal==nil or Distance(Goal,Minion.NavGoal)>160
	local NeedPath=GoalMoved or (Minion.NavPath==nil and not Minion.NavReached)
	if NeedPath and Now>=(Minion.NavRetryAt or 0) then
		Minion.NavRetryAt=Now+0.6
		Minion.NavGoal=FVector(Goal.x,Goal.y,Goal.z)
		local Status,Points=N.Find(Actor.Location,Goal)
		Minion.NavStatus=Status
		Minion.NavPath,Minion.NavIndex=nil,nil
		Minion.NavReached=false;Minion.NavProjectedGoal=nil
		if (Status=="Success" or Status=="PartialPath") and Points and #Points>0 then
			-- 처음부터 내비메시에서 멀리 떨어진 개체를 경로로 순간이동시키지 않는다.
			if Distance(Points[1],Actor.Location)<=220 then
				Minion.NavPath,Minion.NavIndex=Points,1
				Minion.NavProjectedGoal=Points[#Points]
			end
		end
	end
	local Path=Minion.NavPath
	if not Path then return 0 end -- NoPath/NoNavigationData에도 직선 이동하지 않는다.
	local Budget=Speed*dt
	local Travelled=0
	while Path[Minion.NavIndex] and Budget>0 do
		local Point=Path[Minion.NavIndex]
		local Delta=FVector(Point.x-Actor.Location.x,Point.y-Actor.Location.y,0)
		local DistanceToPoint=Delta:Length()
		if DistanceToPoint<1 then
			Minion.NavIndex=Minion.NavIndex+1
		else
			local Wanted=math.min(Budget,DistanceToPoint)
			local Direction=Delta/DistanceToPoint
			local Step=N.Clearance(Minion,Actor.Location,Actor.Location+Direction*Wanted,Peers)
			if Step<0.01 then
				Minion.CrowdBlockedFor=(Minion.CrowdBlockedFor or 0)+dt
				if Minion.CrowdBlockedFor>=0.25 then Bypass(Minion,Direction,Peers,Now) end
				return Travelled/dt
			end
			local Location=Actor.Location+Direction*Step
			Actor.Location=FVector(Location.x,Location.y,Point.z)
			Minion.NavGroundZ=Point.z
			Actor.Rotation=FRotator(0,math.deg(math.atan(Direction.y,Direction.x)),0)
			Minion.Forward=Direction
			Budget=Budget-Step
			Travelled=Travelled+Step
			if Step>=DistanceToPoint then Minion.NavIndex=Minion.NavIndex+1 end
			if Step<Wanted-0.1 then
				Minion.CrowdBlockedFor=(Minion.CrowdBlockedFor or 0)+dt
				return Travelled/dt
			end
			Minion.CrowdBlockedFor=0
		end
	end
	if not Path[Minion.NavIndex] then
		Minion.NavPath=nil
		Minion.NavReached=Minion.NavStatus=="Success"
	end
	return Travelled/dt
end
return N
