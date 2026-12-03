-- 맵 좌표는 HUD 미니맵과 같은 월드 축(+X=위, +Y=오른쪽)을 쓴다.
-- 우물은 챔피언 전용, 실제 넥서스 위치는 미니언 출발/도착점으로 쓴다.
local Structures=Require("Content/Scripts/GarenDemoStructures.lua")
local MidLane={}
for Tier=3,1,-1 do
	for _,Tower in ipairs(Structures.Turrets) do
		if Tower.Team=="Blue" and Tower.Lane=="Mid" and Tower.Tier==Tier then
			-- 2차 포탑 옆의 작은 분리 영역 대신 본 라인의 연결된 내비 폴리곤을 쓴다.
			MidLane[#MidLane+1]=Tower.Location+(Tier==2 and FVector(-500,600,0) or FVector(-800,800,0))
		end
	end
end
MidLane[#MidLane+1]=FVector(0,0,-8)
for Tier=1,3 do
	for _,Tower in ipairs(Structures.Turrets) do
		if Tower.Team=="Red" and Tower.Lane=="Mid" and Tower.Tier==Tier then
			MidLane[#MidLane+1]=Tower.Location+(Tier==1 and FVector(-550,400,0) or FVector(-800,800,0))
		end
	end
end
local LaneEnds={}
for _,Team in ipairs({"Blue","Red"}) do
	local Nexus=Structures.Nexuses[Team]
	local Toward=MidLane[Team=="Blue" and 1 or #MidLane]-Nexus.Location
	Toward=FVector(Toward.x,Toward.y,0);Toward=Toward/Toward:Length()
	LaneEnds[Team]=Nexus.Location+Toward*(Nexus.Radius+450)
end
return {
	Fountains = {
		Blue = FVector(-15000, -16000, -8),
		Red = FVector(14300, 13200, -8),
	},
	Bases = {
		Blue = Structures.Nexuses.Blue.Location,
		Red = Structures.Nexuses.Red.Location,
	},
	-- 맵에 있는 전체 포탑. Rift는 단일 메시이므로 파괴 후에도 맵 외형은 남는다.
	Turrets = Structures.Turrets,
	Nexuses = Structures.Nexuses,
	LaneEnds=LaneEnds,
	-- 포탑 중심을 관통하지 않고 사거리 안을 지나가는 미드 경로(Blue → Red).
	MidLane = MidLane,
}
