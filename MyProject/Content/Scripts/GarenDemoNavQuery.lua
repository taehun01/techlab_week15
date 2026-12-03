-- 씬의 GarenNavQuery(ACharacter) 전용. 미니언 출발점으로 질의만 한다.
-- 충돌/메시/카메라가 없으며 어떤 플레이어의 빙의나 이동 상태도 바꾸지 않는다.
local Navigation=Require("Content/Scripts/GarenDemoMinionNavigation.lua")
local Query
local function Register()
	Query=function(From,Goal)
		local Saved=obj.Location
		obj.Location=FVector(From.x,From.y,From.z+225)
		-- 네이티브 함수를 pcall에 직접 넘기면 호출자 환경이 C pcall이 되어 obj를 잃는다.
		local Ok,Status,Points=pcall(function()
			local Result,Path=FindNavPath(Goal,1000,600)
			return Result,Path
		end)
		obj.Location=Saved
		if not Ok then return "Error",nil end
		return Status,Points
	end
	Navigation.Register(Query)
end
function BeginPlay()
	obj:SetCollisionEnabled("NoCollision")
	Register()
end
function OnReload() Register() end
function EndPlay() Navigation.Unregister(Query) end
