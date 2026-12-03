-- 봇 전용 판단은 BotBrain, 전투 규칙은 플레이어와 같은 Champion 모듈을 사용한다.
local Engine=setmetatable({},{__index=function(Self,Name)
    local Fn=function(...) return _ENV[Name](...) end
    rawset(Self,Name,Fn);return Fn
end})
local S=script_state
local Config={Team="Red",Enemy="GarenPlayer",Title="적 가렌",Controlled=false}
local C=Require("Content/Scripts/GarenDemoChampion.lua")(Engine,obj,S,Config)
local Brain=Require("Content/Scripts/GarenDemoBotBrain.lua")(Engine,obj,S,C)
Config.ValidatePath=Brain.ValidatePath
Config.Chase=function(Goal,Radius)return Brain.Chase(Goal,Radius) end
local SkillOrder={"Q","E","W","E","E","R","E","Q","E","Q","R","Q","Q","W","W","R","W","W"}
local function Learn()
    for _=1,18 do
        if C.SkillPoints()<=0 then break end
        local Spent=C.Rank("Q")+C.Rank("W")+C.Rank("E")+C.Rank("R")
        local Key=SkillOrder[Spent+1]
        if not Key or not C.CanLearn(Key) then
            Key=nil
            for _,Candidate in ipairs({"R","E","Q","W"}) do
                if C.CanLearn(Candidate) then Key=Candidate;break end
            end
        end
        if not Key then break end
        C.Learn(Key)
    end
end
function BeginPlay()
    for _,Key in ipairs({"FinisherUntil","AvoidTowerUntil","TowerEvadeRepathAt","BotRepathAt","BotGoal","BotShopAt","EnemyMemory","EnemyESeenUntil","EnemyWSeenUntil","BotIgniteUntil","AllowedTower","FarmSamples","HiddenStopDone","InterceptAt","Mode","KillPlan"}) do S[Key]=nil end
    C.Begin();Learn();S.NextThink=1
    for _,Key in ipairs({"WatchAt","WatchPosition","WatchTarget","WatchTargetHP","StalledFor","RecoveryCount","EnemyRSeenUntil","EnemyQSeenUntil","FarmWaitAt","FarmWaitTarget"}) do S[Key]=nil end
end
function OnReload()
    C.Reload();S.NextThink=0;S.AllowedTower=nil;S.BotGoal=nil
end
function Tick(DeltaTime)
    if not S.Graph then return end
    Brain.BeforeStep()
    C.Tick(DeltaTime)
    Learn();Brain.Shop();Brain.Tick()
end
function EndPlay() C.End() end
