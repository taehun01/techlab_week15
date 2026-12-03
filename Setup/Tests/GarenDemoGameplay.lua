-- 저장소 루트에서 lua Setup/Tests/GarenDemoGameplay.lua
-- 실제 게임 모듈 + 엔진 API 대역. 에디터에서 좌표/외형/길찾기 확인은 별도로 필요하다.
-- 실제 엔진과 같이 utf8 표준 라이브러리가 없는 환경에서 상점을 검증한다.
utf8=nil
local Vec = {}
Vec.__index = Vec
function FVector(x, y, z) return setmetatable({ x = x, y = y, z = z }, Vec) end
function Vec.__add(a, b) return FVector(a.x+b.x, a.y+b.y, a.z+b.z) end
function Vec.__sub(a, b) return FVector(a.x-b.x, a.y-b.y, a.z-b.z) end
function Vec.__mul(a, b) return FVector(a.x*b, a.y*b, a.z*b) end
function Vec.__div(a, b) return FVector(a.x/b, a.y/b, a.z/b) end
function Vec:Length() return math.sqrt(self.x*self.x + self.y*self.y + self.z*self.z) end
function FRotator(p, y, r) return { pitch=p, yaw=y, roll=r } end
local Cache = {}
function Require(path)
	if not Cache[path] then Cache[path] = assert(loadfile("MyProject/" .. path))() end
	return Cache[path]
end
local function Equal(a, b, message)
	assert(a == b, (message or "mismatch") .. ": " .. tostring(a) .. " ~= " .. tostring(b))
end
local function Near(a, b) assert((a-b):Length() < 0.01, "position mismatch") end
local function Graph()
	local G={ Bools={}, Floats={}, States={},Transitions={} }
	function G:StateMachine() return self end
	function G:AddState(name,node,options)
		local state={Name=name,Options=options};self.States[name]=state;return state
	end
	function G:AddTransition(from,to,rule,options)
		self.Transitions[#self.Transitions+1]={From=from,To=to,Rule=rule,Priority=options and options.Priority or 0}
	end
	function G:Step(name)
		local state=assert(self.States[name])
		for _=1,8 do
			local choices={}
			for _,t in ipairs(self.Transitions)do
				if t.To~=state and (not t.From or t.From==state) then choices[#choices+1]=t end
			end
			table.sort(choices,function(a,b)return a.Priority<b.Priority end)
			local chosen
			for _,t in ipairs(choices)do
				local r=t.Rule;local pass=false
				if r.Bool then pass=(self.Bools[r.Bool] or false)==(r.Value~=false)
				elseif r.Float then local value=self.Floats[r.Float] or 0;pass=r.Op==">" and value>r.Value or r.Op=="<=" and value<=r.Value end
				if pass then chosen=t;break end
			end
			if not chosen then break end
			state=chosen.To
			local enter=state.Options and state.Options.OnEnter
			if enter and enter.Bool then self.Bools[enter.Bool]=enter.Value end
		end
		return state.Name
	end
	return setmetatable(G, { __index = function(_, key)
		if key == "SetBool" then return function(self, k, v) self.Bools[k]=v end end
		if key == "SetFloat" then return function(self, k, v) self.Floats[k]=v end end
		return function() return Graph() end
	end })
end
local function Actor(at)
	local a = { Location=at, Rotation=FRotator(0,0,0), Velocity=FVector(0,0,0), Scale=FVector(1,1,1) }
	function a:IsValid() return not self.Destroyed end
	function a:Destroy() self.Destroyed=true end
	function a:SetText(text) self.Text=text end
	function a:SetEffectMaterial() end
	function a:SetEffectColor() end
	function a:SetMaterialTint() end
	function a:SetCollisionEnabled() end
	function a:CreateAnimGraph() return Graph() end
	return a
end
local Values, Actors, Tasks = {}, {}, {}
local Engine = {}
function Engine.GetGameValue(k, default) if Values[k] == nil then return default end; return Values[k] end
function Engine.SetGameValue(k, v) assert(type(v) == "number", "GameValue only accepts numbers"); Values[k]=v end
function Engine.GetActorByName(name) return Actors[name] end
local cameraArm=Actor(FVector(0,0,0))
function Engine.GetComponentByName() return cameraArm end
function Engine.SpawnMesh(_, at, rotation, scale)
	local Mesh=Actor(at);if rotation then Mesh.Rotation=rotation end;if scale then Mesh.Scale=scale end;return Mesh
end
function Engine.SpawnSkeletalMesh(_, at) return Actor(at) end
function Engine.SpawnText(text, at) local a=Actor(at); a.Text=text; return a end
function Engine.FindNavPath(goal) return "Success", {goal} end
function Engine.MoveToLocation() return "Success" end
function Engine.StartCameraShake() error("camera shake must remain disabled") end
function Engine.StartHitStop() end
function Engine.GetViewportSize() return 1920,1080 end
function Engine.GetMousePosition() return 0,0 end
function Engine.WorldToHUD() return 960,540 end
function Engine.LineTrace() return nil end
function wait(seconds) return coroutine.yield(seconds) end
function Engine.StartCoroutine(fn)
	local co=coroutine.create(fn)
	local ok, delay=coroutine.resume(co)
	assert(ok, delay)
	if coroutine.status(co) ~= "dead" then Tasks[#Tasks+1]={ Co=co, Delay=delay or 0 } end
end
local function Advance(dt)
	for index=#Tasks,1,-1 do
		local task=Tasks[index]
		task.Delay=task.Delay-dt
		if task.Delay <= 0 then
			local ok, delay=coroutine.resume(task.Co)
			assert(ok, delay)
			if coroutine.status(task.Co)=="dead" then table.remove(Tasks,index) else task.Delay=delay or 0 end
		end
	end
end
for _, name in ipairs({"Layout","Turrets","Champion","Minions","Bot","Player","HUD","FX","Balance","Progression","Controls","Vision"}) do
	assert(loadfile("MyProject/Content/Scripts/GarenDemo" .. name .. ".lua"))
end
local Layout=Require("Content/Scripts/GarenDemoLayout.lua")
local M=Require("Content/Scripts/GarenDemoMinions.lua")
local T=Require("Content/Scripts/GarenDemoTurrets.lua")
local V=Require("Content/Scripts/GarenDemoVision.lua")
local Champion=Require("Content/Scripts/GarenDemoChampion.lua")
local function Reset()
	V.Clear()
	T.Clear(); M.Clear()
	Values, Actors, Tasks = {}, {}, {}
	Require("Content/Scripts/GarenDemoMinionNavigation.lua").Register(function(from,goal)return "Success",{from,goal}end)
	M.Init(Engine); T.Init(Engine,M)
end
local function Structure(team, kind)
	for _, s in ipairs(T.List) do if s.Team==team and s.Kind==kind then return s end end
end
local function DestroyLane(team, lane)
	for _, s in ipairs(T.List) do
		if s.Team==team and s.Kind=="Turret" and s.Lane==(lane or "Mid") then T.Damage(s,9999) end
	end
end
local function NewChampion(team)
	local a=Actor(FVector(0,0,219))
	a.Name=team=="Blue" and "GarenPlayer" or "GarenBot"
	Actors[a.Name]=a
	local state={}
	local c=Champion(Engine,a,state,{Team=team,Enemy=team=="Blue" and "GarenBot" or "GarenPlayer",Controlled=false})
	c.Begin()
	return c,a,state
end
local function NewMinion(team, at)
	local m={ Team=team, Actor=Actor(at), Graph=Graph(), HP=M.MaxHP }
	M.List[#M.List+1]=m
	return m
end

Reset()
for _, team in ipairs({"Blue","Red"}) do
	local c,a,s=NewChampion(team)
	Near(c.Feet(), Layout.Fountains[team]+FVector(0,0,2))
	assert(c.InFountain())
	a.Location=Layout.Bases[team]+FVector(0,0,s.HalfHeight)
	assert(not c.InFountain(), "nexus must not heal")
	s.HP=500; s.LastDamagedAt=0; c.Tick(0.1); Equal(c.HP(),500)
	assert(c.Recall()); c.Tick(8.1)
	Near(c.HomeLocation(),a.Location)
	Equal(s.RecallEnd,nil)
	Engine.SetGameValue("GarenDemo."..team..".PendingDamage",2000)
	c.Tick(0.1); assert(c.IsDead())
	Equal(Values["GarenDemo."..(team=="Blue" and "Red" or "Blue")..".Kills"] or 0,0,"environmental death is not a champion kill")
	c.Tick(6.1); assert(not c.IsDead()); Near(c.HomeLocation(),a.Location)
end
print("PASS fountain spawn, nexus no-heal, recall and respawn for both teams")

Reset()
Equal(#Layout.Turrets,18,"all baked map turrets registered")
local counts={Blue=0,Red=0}
for _, tower in ipairs(T.List) do
	if tower.Kind=="Turret" then
		counts[tower.Team]=counts[tower.Team]+1
		local attacker=tower.Team=="Blue" and "Red" or "Blue"
		Equal(T.Pick(attacker,tower.Location),tower,"actual tower footprint selectable")
		Equal(T.Pick(tower.Team,tower.Location),nil,"friendly tower excluded")
		local origin=FVector(tower.Location.x,tower.Location.y,tower.Height+1000)
		local direction=FVector(0,0,-1)
		Equal(T.PickRay(attacker,origin,direction,{ImpactPoint=FVector(origin.x,origin.y,tower.Height)}),tower,"tower top selectable")
		Equal(T.PickRay(attacker,origin,direction,{ImpactPoint=origin+direction*100}),nil,"occluder blocks selection")
		local before=tower.HP;T.Damage(tower,50);Equal(tower.HP,before-50)
	end
end
Equal(counts.Blue,9);Equal(counts.Red,9)
Near(Structure("Red","Turret").Location,FVector(2033.09,2060.35,-8))
for index=1,18 do
	Reset()
	local tower=T.List[index]
	local attacker=tower.Team=="Blue" and "Red" or "Blue"
	local name=attacker=="Blue" and "GarenPlayer" or "GarenBot"
	Actors[name]=Actor(tower.Location+FVector(700,0,225))
	Engine.SetGameValue("GarenDemo."..attacker..".Alive",1)
	T.Tick(0.01);Equal(tower.Target.Team,attacker)
	T.Tick(0.4);Equal(Values["GarenDemo."..attacker..".PendingDamage"],150,"both teams' towers fire")
end
print("PASS all 18 actual tower positions, top clicks, occlusion, health and symmetric tower fire")

Reset()
local blue=Structure("Blue","Turret")
local nexus=Structure("Blue","Nexus")
assert(not T.Attackable(nexus)); Equal(T.Damage(nexus,9999),false); Equal(nexus.HP,nexus.MaxHP)
local red=Actor(blue.Location+FVector(600,0,225)); red.Name="GarenBot"; Actors.GarenBot=red
Engine.SetGameValue("GarenDemo.Red.Alive",1)
local minion=NewMinion("Red",blue.Location+FVector(500,0,0))
T.Tick(0.01); Equal(blue.Target.Minion,minion,"minion priority")
T.Tick(0.4); Equal(minion.HP,320,"projectile damage")
T.OnChampionDamage("Red","Blue"); T.Tick(1.2)
Equal(blue.Target.Team,"Red","champion aggro overrides minion")
T.Tick(0.4); Equal(Values["GarenDemo.Red.PendingDamage"],150)
red.Location=blue.Location+FVector(T.Range+500,0,0)
T.Tick(0.01); Equal(blue.Target.Minion,minion,"out of range champion dropped")
T.Damage(blue,9999); assert(not T.Alive(blue)); assert(not T.Attackable(nexus))
DestroyLane("Blue"); assert(T.Attackable(nexus))
T.Tick(2); Equal(blue.Target,nil,"destroyed turret stops attacking")
Equal(T.Pick("Red",blue.Location),nil,"dead turret cannot be picked")
T.Damage(nexus,9999); Equal(T.Winner,"Red"); Equal(Values["GarenDemo.Winner"],2)
T.Tick(0.1); Equal(#T.Shots,0)
local hp=Structure("Red","Turret").HP
T.Damage(Structure("Red","Turret"),100); Equal(Structure("Red","Turret").HP,hp)
print("PASS target priority, aggro, projectiles, destruction, protected nexus, defeat and combat stop")

Reset()
local c,a,s=NewChampion("Blue")
assert(c.Learn("Q"))
local turret=Structure("Red","Turret")
a.Location=turret.Location+FVector(T.Radius+100,0,s.HalfHeight)
assert(c.AttackTurret(turret)); c.Tick(0.01); Advance(0.36)
Equal(turret.HP,turret.MaxHP-66,"champion basic attack turret")
assert(c.CastQ()); c.Tick(0.01); Advance(0.36)
Equal(turret.HP,turret.MaxHP-66-129,"Q empowered tower attack")
c.StopAttack(); Equal(s.TargetTurret,nil)
DestroyLane("Red")
T.Damage(Structure("Red","Nexus"),9999)
Equal(T.Winner,"Blue"); Equal(Values["GarenDemo.Winner"],1)
local time=c.Now(); c.Tick(10); Equal(c.Now(),time,"game time frozen")
print("PASS champion turret attacks, Q, target clear, victory and frozen time")

Reset()
-- 실제 미니언 모듈로 웨이브 생성과 포탑 공격까지 실행한다.
M.Tick(5.1); Equal(#M.List,12)
Equal(M.List[1].Kind,"Melee"); Equal(M.List[4].Kind,"Ranged")
M.Clear(); M.Tick(30); M.Clear(); M.Tick(30); Equal(#M.List,14)
local siege=M.List[7]
Equal(siege.Kind,"Siege")
M.List={siege}
assert(#siege.Route==#Layout.MidLane+1 and siege.RouteIndex==1)
local target=Structure(siege.Team=="Blue" and "Red" or "Blue","Turret")
siege.Actor.Location=target.Location+FVector(600,0,0)
M.Tick(0.6); Equal(siege.Target.Kind,"Turret")
Advance(0.5)
for _=1,35 do Advance(1/60) end
Equal(target.HP,target.MaxHP-40,"minion attacks turret")
DestroyLane(target.Team); T.Damage(Structure(target.Team,"Nexus"),9999)
local position=siege.Actor.Location
M.Tick(20); Near(siege.Actor.Location,position)
T.Clear(); Equal(#T.List,0); Equal(#T.Shots,0); Equal(T.Winner,nil)
Reset(); Equal(Values["GarenDemo.Winner"],0); assert(T.Attackable(Structure("Red","Turret")))
print("PASS minion route, siege turret attack, game-over freeze and session reset")

-- 실제 봇 스크립트의 콜백을 별도 환경에서 구동한다.
local env=setmetatable({ script_state={}, obj=Actor(FVector(0,0,219)) }, {__index=function(_,key) return Engine[key] or _G[key] end})
Actors.GarenBot=env.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoBot.lua","t",env))()
env.BeginPlay()
env.Tick(1.1)
Equal(env.script_state.AttackTarget,false,"bot waits for minion escort")
local objective=Structure("Blue","Turret")
NewMinion("Red",objective.Location+FVector(700,0,0))
NewMinion("Red",objective.Location+FVector(750,0,0))
T.Tick(0.01)
env.Tick(0.4)
Equal(env.script_state.TargetTurret,objective,"bot pushes with escort")
env.obj.Location=objective.Location+FVector(700,0,225)
M.List={}
T.Tick(0.1)
env.Tick(0.4)
Equal(env.script_state.Mode,"EvadeTurret"); Equal(env.script_state.AttackTarget,false)
print("PASS bot escort push and turret retreat")

Reset()
blue=Structure("Blue","Turret")
red=Actor(blue.Location+FVector(600,0,225)); Actors.GarenBot=red
Engine.SetGameValue("GarenDemo.Red.Alive",1)
T.Tick(0.01); Equal(#T.Shots,1)
T.Damage(blue,9999); T.Tick(0.4)
Equal(Values["GarenDemo.Red.PendingDamage"] or 0,0,"destroyed turret cancels in-flight shot")
Equal(#T.Shots,0)
print("PASS in-flight shot cleanup on turret destruction")

Reset()
c,a,s=NewChampion("Blue")
local enemy,enemyActor=NewChampion("Red")
a.Location=FVector(0,0,219); enemyActor.Location=FVector(100,0,219)
assert(c.AttackEnemy()); c.Tick(0.01); Advance(0.36); enemy.Tick(0.01)
Engine.SetGameValue("GarenDemo.Red.PendingDamage",9999)
enemy.Tick(0.01); Equal(Values["GarenDemo.Blue.Kills"],1,"recent champion hit receives kill credit")

-- HUD 갱신 간격 사이에 승패가 결정되어 게임 시간이 멈추는 경계 사례.
local widgets={}
local allowed={}
local widgetTypes={}
for _,file in ipairs({"GarenDemoHUD.widget","GarenDemoStructures.widget","GarenDemoExperience.widget"}) do
	local asset=assert(io.open("MyProject/Content/UI/GarenDemo/"..file,"rb"))
	local source=asset:read("*a");asset:close()
	for kind,name in source:gmatch('"Class":%s*"([^"]+)".-"WidgetName":%s*"([^"]+)"') do allowed[name]=true;widgetTypes[name]=kind end
end
local widget={}
function widget:IsValid() return true end
function widget:Find(name)
	assert(allowed[name],"Missing HUD asset widget: "..name)
	if not widgets[name] then
		local item={}
		function item:SetText(v) assert(widgetTypes[name]=="UTextBlock","SetText requires TextBlock: "..name);self.Text=v end
		function item:SetPercent(v) assert(widgetTypes[name]=="UProgressBar","SetPercent requires ProgressBar: "..name);self.Percent=v end
		function item:SetPosition(x,y) self.X,self.Y=x,y end
		function item:SetColor() assert(widgetTypes[name]=="UTextBlock" or widgetTypes[name]=="UProgressBar","SetColor unsupported for "..name) end
		widgets[name]=item
	end
	return widgets[name]
end
s.HUDWidget=widget; s.HUDRefs={}; s.HUDText={}
local HUD=Require("Content/Scripts/GarenDemoHUD.lua")(Engine)
HUD.Update(s,c)
assert(s.HUDNextUpdate>c.Now())
Engine.SetGameValue("GarenDemo.Winner",1)
HUD.Update(s,c)
Equal(widgets.RespawnText.Text,"승리!","victory display bypasses frozen HUD clock")
Engine.SetGameValue("GarenDemo.Winner",2)
HUD.Update(s,c)
Equal(widgets.RespawnText.Text,"패배")
print("PASS champion kill attribution and victory/defeat HUD with frozen clock")
T.Clear(); M.Clear()

-- 성장/랭크 제한과 아이템의 실제 챔피언 능력치 연결.
Reset()
c,a,s=NewChampion("Blue")
Equal(c.Level(),1); Equal(c.SkillPoints(),1); Equal(c.Rank("Q"),0)
assert(not c.CastQ()); assert(not c.Learn("R")); assert(c.Learn("Q")); assert(not c.Learn("Q"))
assert(c.Buy(1)); Equal(c.Gold(),150); Equal(c.Stats.AttackDamage,76)
assert(not c.Buy(2),"insufficient gold")
assert(c.Sell(1)); Equal(c.Gold(),395); Equal(c.Stats.AttackDamage,66)
assert(c.Buy(3)); Equal(c.Stats.MoveSpeed,365*1.8)
s.Gold=500; assert(not c.Buy(3),"boots are unique")
a.Location=FVector(0,0,219); assert(not c.Buy(1),"shop requires fountain")
Engine.SetGameValue("GarenDemo.Blue.PendingXP",267)
c.Tick(0.01); Equal(c.Level(),2); Equal(c.SkillPoints(),1)
assert(not c.Learn("Q"),"rank two requires level three"); assert(c.Learn("E"))
Engine.SetGameValue("GarenDemo.Blue.PendingXP",267*4)
c.Tick(0.01); Equal(c.Level(),6); assert(c.Learn("R")); assert(not c.Learn("R"))
Engine.SetGameValue("GarenDemo.Blue.PendingXP",100000)
c.Tick(0.01); Equal(c.Level(),18); Equal(c.XP(),0)
local oldHP=c.Stats.MaxHP
c.Reload(); Equal(c.Stats.MaxHP,oldHP,"reload preserves growth and items")
print("PASS level growth, level cap, skill rank gates, item purchase/sale/unique boots and reload")

Reset()
c,a,s=NewChampion("Blue"); enemy,enemyActor=NewChampion("Red")
a.Location=FVector(0,0,219); enemyActor.Location=FVector(100,0,219)
assert(c.Learn("Q")); assert(c.CastQ()); Equal(c.Cooldown("Q"),8)
assert(c.AttackEnemy()); c.Tick(0.01); Advance(0.36)
Equal(Values["GarenDemo.Red.SilencedUntil"],1.51)
assert(enemy.Learn("E")); assert(not enemy.CastE(),"silence blocks spells")
assert(enemy.CanCast("D"),"silence does not block summoner spells")
enemy.Tick(1.6); assert(enemy.CastE()); Equal(enemy.Cooldown("E"),12)
assert(not enemy.CastE(),"cannot cancel E in first second")
enemy.Tick(1.1); assert(enemy.CastE()); assert(not enemy.IsSpinning())
assert(math.abs(enemy.Cooldown("E")-9)<0.001)
Equal(c.Stats.Cooldowns.D,180); Equal(c.Stats.Cooldowns.F,300)
print("PASS original-duration cooldowns, Q silence, summoner exception and E cancellation")

Reset()
c,a,s=NewChampion("Blue"); assert(c.Learn("W"))
a.Location=FVector(0,0,219)
local before=c.HP()
Engine.SetGameValue("GarenDemo.Blue.PendingTrueDamage",100); c.Tick(0.01)
Equal(c.HP(),before-100,"true damage bypasses armor")
assert(c.CastW()); before=c.HP()
Engine.SetGameValue("GarenDemo.Blue.PendingDamage",100); c.Tick(0.01)
assert(c.HP()>before-1,"W shield absorbs mitigated physical damage")
print("PASS armor, true damage and W shield")

Reset()
c,a,s=NewChampion("Blue")
local minion=NewMinion("Red",a.Location+FVector(150,0,0)); minion.Kind="Melee"
M.Damage(minion,10000,"Blue"); c.Tick(0.01)
Equal(c.XP(),60); Equal(c.Gold(),521); Equal(s.CS,1)
local gold=c.Gold()
minion=NewMinion("Red",a.Location+FVector(150,0,0)); minion.Kind="Ranged"
M.Damage(minion,10000); c.Tick(0.01)
Equal(c.XP(),89); Equal(c.Gold(),gold,"nearby XP without last-hit gold")
M.Damage(minion,10000,"Blue"); c.Tick(0.01); Equal(c.XP(),89,"no duplicate death rewards")
local nearby=NewMinion("Red",a.Location+FVector(200,0,0))
assert(c.AttackMove(a.Location+FVector(5000,0,0),true)); c.Tick(0.01)
Equal(s.TargetMinion,nearby,"attack move acquires nearby minion even for distant cursor")
c.StopAttack(); Equal(s.AttackMoveGoal,nil)
print("PASS last-hit gold, nearby XP, no duplicate rewards and attack move acquisition")

local Controls=Require("Content/Scripts/GarenDemoControls.lua")
local settings={}; Controls.Init(settings)
assert(Controls.Rebind(settings,"Stop","Q")); Equal(settings.Keys.Stop,"Q"); Equal(settings.Keys.Q,"S")
assert(not Controls.Rebind(settings,"Stop","escape"))
local goal,inside=Controls.MapToWorld(Engine,1764,924)
assert(inside); Near(goal,FVector(-500,-1500,-8))
Engine.GetViewportSize=function() return 1280,720 end
goal,inside=Controls.MapToWorld(Engine,1176,616)
assert(inside); Near(goal,FVector(-500,-1500,-8))
local _,outside=Controls.MapToWorld(Engine,1,1); Equal(outside,false)
Engine.GetViewportSize=function() return 1920,1080 end
print("PASS key swapping and minimap coordinate conversion at 1080p and 720p")

Reset()
c,a,s=NewChampion("Blue"); enemy,enemyActor=NewChampion("Red")
a.Location=FVector(0,0,219); enemyActor.Location=FVector(10000,10000,219)
V.Init(Engine,M,T)
assert(not c.VisibleEnemy()); assert(not c.AttackEnemy(),"hidden champion cannot be targeted")
enemyActor.Location=FVector(1000,0,219); M.Clock=M.Clock+0.2
assert(c.VisibleEnemy())
local oldTrace=Engine.LineTrace
Engine.LineTrace=function(from,to) return {ImpactPoint=from+(to-from)*0.5} end
M.Clock=M.Clock+0.2; assert(not c.VisibleEnemy(),"wall occludes vision")
Engine.LineTrace=oldTrace; M.Clock=M.Clock+0.2
Engine.SetGameValue("GarenDemo.Blue.Alive",0)
assert(not c.VisibleEnemy(),"dead champion grants no vision")
NewMinion("Blue",FVector(900,0,-8)); M.Clock=M.Clock+0.2; assert(c.VisibleEnemy(),"allied minion grants vision")
print("PASS hidden targets, wall occlusion and allied shared vision")

-- 실제 플레이어 입력 코드와 HUD 에셋으로 메뉴, 강화, 미니맵 이동을 구동한다.
Reset()
local Pressed,Down={},{}
local MouseX,MouseY,Left,Right=0,0,false,nil
Engine.IsKeyPressed=function(k) return Pressed[k] or Pressed[string.lower(k)] or false end
Engine.IsKeyDown=function(k) return Down[k] or false end
Engine.IsLeftMouseButtonPressed=function() return Left end
Engine.ConsumeCursorClick=function() local click=Right; Right=nil; if click then return click[1],click[2] end end
Engine.GetMousePosition=function() return MouseX,MouseY end
Engine.GetMouseCaptureMode=function() return "NoCapture" end
Engine.IsWorldClickEnabled=function() return false end
Engine.SetWorldClickEnabled=function() return true end
Engine.SetMouseCaptureMode=function() return true end
Engine.SetIgnoreMoveInput=function() end
Engine.SetIgnoreLookInput=function() end
Engine.IsPlayerControlled=function() return true end
Engine.CreateWidget=function() return widget end
Engine.ScreenToWorldRay=function() return FVector(0,0,1000),FVector(0,0,-1) end
function widget:AddToViewport() end
local playerEnv=setmetatable({script_state={},obj=Actor(FVector(0,0,219))},{__index=function(_,k) return Engine[k] or _G[k] end})
Actors.GarenPlayer=playerEnv.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoPlayer.lua","t",playerEnv))()
playerEnv.BeginPlay()
local function Input(keys,down,left,x,y,right)
	Pressed,Down,Left=keys or {},down or {},left or false
	MouseX,MouseY,Right=x or 0,y or 0,right
	playerEnv.Tick(0.06)
	Pressed,Down,Left={},{},false
end
Input({Q=true},{ctrl=true}); Equal(playerEnv.script_state.Ranks.Q,1)
Input(nil,nil,true,1300,1050); assert(playerEnv.script_state.ShopOpen,"gold button opens shop without utf8 library")
Input({["1"]=true}); Equal(playerEnv.script_state.Inventory[1],"Sword")
Input({escape=true}); assert(not playerEnv.script_state.ShopOpen)
Input({escape=true}); assert(playerEnv.script_state.SettingsOpen)
Input(nil,nil,true,650,692); Equal(playerEnv.script_state.QuickCast,false)
Input(nil,nil,true,650,385); Equal(playerEnv.script_state.Rebinding,"Q")
Input({Z=true}); Equal(playerEnv.script_state.Keys.Q,"Z")
Input({escape=true}); assert(not playerEnv.script_state.SettingsOpen)
Input({Z=true}); Equal(playerEnv.script_state.AimAction,"Q")
Input(nil,nil,true,600,600); Equal(playerEnv.script_state.AimAction,nil); assert(playerEnv.script_state.QReadyAt>0)
Input(nil,nil,false,0,0,{1764,924})
assert(playerEnv.script_state.UseNav,"minimap click issues movement")
HUD.UpdateWorld(playerEnv.script_state,{
	Now=function() return 1 end,IsDead=function() return false end,HP=function() return 690 end,
	Stats={MaxHP=690},LastDamagedAt=function() return 0 end,Enemy=function() return nil end,
	EnemyHP=function() return 690 end,EnemyMaxHP=function() return 690 end,VisibleEnemy=function() return false end,
	EnemyAlive=function() return false end,
},playerEnv.obj,M,0.016)
Equal(widgets.MapEnemy.X,-1000,"enemy minimap marker hidden")
print("PASS player skill allocation, shop, settings, rebind, normal cast, minimap movement and actual HUD widget names")

-- 롤 스타일 상점: 선택과 구매 분리, 상세 정보, 더블클릭, 판매, 검색과 소비 아이템.
local Shop=Require("Content/Scripts/GarenDemoShop.lua")
local ps=playerEnv.script_state
ps.Gold=1000
Input(nil,nil,true,1300,1050); assert(ps.ShopOpen)
Input(nil,nil,true,910,405)
Equal(ps.ShopSelected,4); Equal(ps.Gold,1000,"single click only selects")
Equal(widgets.ShopDetailName.Text,"도란의 방패")
assert(widgets.ShopDetailStats.Text:find("체력"))
Input(nil,nil,true,1314,795)
Equal(ps.Inventory[2],"Shield"); Equal(ps.Gold,550)
Input(nil,nil,true,1026,405)
Input(nil,nil,true,1026,405)
Equal(ps.Inventory[3],"Potion"); Equal(ps.Gold,500,"double click buys potion")
Input(nil,nil,true,672,766)
Equal(ps.ShopInventorySlot,3)
Input(nil,nil,true,964,815)
Equal(#ps.Inventory,2); Equal(ps.Gold,520,"selected inventory item uses official sell price")
Input({["5"]=true}); Equal(ps.Inventory[3],"Potion")
Input(nil,nil,true,600,260); assert(ps.ShopSearching)
Input({S=true}); Input({W=true}); Input({O=true}); Input({R=true}); Input({D=true})
Equal(ps.ShopSearch,"sword"); Equal(#Shop.List(ps),1)
Equal(Shop.List(ps)[1],1)
assert(not ps.SettingsOpen,"O types into search instead of opening settings")
Input({enter=true}); assert(not ps.ShopSearching)
ps.ShopSearch=""; ps.ShopTab="Consumable"; Equal(Shop.List(ps)[1],5)
ps.ShopTab="All"; ps.ShopCategory="Defense"; Equal(#Shop.List(ps),2)
Input({escape=true}); assert(not ps.ShopOpen)
playerEnv.obj.Location=FVector(0,0,219)
ps.HP=500; ps.LastDamagedAt=ps.Clock
Input({["3"]=true})
Equal(#ps.Inventory,2); assert(ps.PotionUntil>ps.Clock)
local healed=ps.HP
playerEnv.Tick(1)
assert(math.abs(ps.HP-healed-8.8)<0.001,"official potion and Doran regen apply")
print("PASS shop selection/details, shield purchase, double-click potion purchase, selling, search/filter and potion use")

Reset()
c,a,s=NewChampion("Blue")
assert(c.Buy(4)); Equal(c.Stats.Armor,38); Equal(c.Stats.MaxHP,800)
assert(c.Sell(1)); Equal(c.Stats.Armor,38); Equal(c.Stats.MaxHP,690)
s.Gold=500; assert(c.Buy(5)); assert(not c.UseItem(1),"full health does not consume potion")
Equal(#s.Inventory,1)
a.Location=FVector(0,0,219); s.HP=400; s.LastDamagedAt=0
assert(c.UseItem(1)); Equal(#s.Inventory,0)
s.Inventory={"Potion"}; assert(not c.UseItem(1),"active potion cannot be stacked"); Equal(#s.Inventory,1)
Engine.SetGameValue("GarenDemo.Blue.PendingDamage",10000)
c.Tick(0.1); assert(c.IsDead()); Equal(c.PotionIn(),0,"death clears potion regeneration")
print("PASS shield stat removal, full-health/active potion guards and potion cancellation on death")

-- 컨트롤러가 움직이지 않아도 Lua가 투영 시작점을 건너뛰고 경로를 완료해야 한다.
Reset()
c,a,s=NewChampion("Blue")
a.Location=FVector(0,0,229)
local originalFind=Engine.FindNavPath
Engine.FindNavPath=function(goal) return "Success",{FVector(-120,0,0),FVector(600,0,0),goal} end
assert(c.MoveToPoint(FVector(1000,600,0)))
assert(s.PathIndex==2,"skip unreachable projected start point")
for _=1,220 do c.Tick(0.016) end
assert((a.Location-FVector(1000,600,229)):Length()<50,"Lua route reaches target without native controller")
assert(#c.Route()==1,"finished route clears minimap path")
c.Stop();Equal(s.Path,nil)
Engine.FindNavPath=originalFind
print("PASS movement resumes without native path follower and route clears at destination")

local Camera=Require("Content/Scripts/GarenDemoCamera.lua")
Camera.Init(Engine,s,a)
Camera.Focus(s,FVector(8000,9000,0),a)
local focus=s.CameraFocus
Camera.Tick(Engine,s,a,0)
Equal(s.CameraLocked,false)
Near(s.CameraFocus,focus)
a.Rotation=FRotator(0,90,0);Camera.Tick(Engine,s,a,0)
local offset=focus-a.Location
assert(math.abs(cameraArm.Location.x-offset.y)<0.01)
Camera.Toggle(s,a);Camera.Tick(Engine,s,a,0)
assert(s.CameraLocked);Near(cameraArm.Location,s.CameraBase)
print("PASS minimap camera anchor, rotation compensation and space lock toggle")

local Wards=Require("Content/Scripts/GarenDemoWards.lua")
Wards.Init(Engine)
assert(not Wards.Place(a,a.Location+FVector(2000,0,0)),"ward range enforced")
assert(Wards.Place(a,a.Location+FVector(100,0,-200)));Equal(Wards.Charges,1)
assert(Wards.Place(a,a.Location+FVector(200,0,-200)));Equal(Wards.Charges,0)
assert(not Wards.Place(a,a.Location));Wards.Tick(90.1)
Equal(Wards.Charges,1);Equal(#Wards.List,0)
Wards.Clear()
print("PASS separate ward charges, placement range, lifetime and recharge")

local Floating=Require("Content/Scripts/GarenDemoFloatingText.lua")
Floating.Clear();Floating.Add("+21 G",a.Location,70,1,90,{1,0.82,0.25})
HUD.UpdateWorld(ps,{
	Now=function()return 1 end,IsDead=function()return false end,HP=function()return 690 end,
	Stats={MaxHP=690},LastDamagedAt=function()return 0 end,Enemy=function()return nil end,
	EnemyHP=function()return 690 end,EnemyMaxHP=function()return 690 end,VisibleEnemy=function()return false end,
	Route=function()return {FVector(0,0,0),FVector(1000,1000,0)} end,
},a,M,0.016)
Equal(widgets.WorldFloat0.Text,"+21 G");assert(widgets.WorldFloat0.X~=-1000)
assert(widgets.MapRoute0.X~=-1000)
Floating.Tick(1.1);Equal(#Floating.List,0)
assert(not allowed.ControlHelp and not allowed.AimHelp,"persistent guidance removed from widget asset")
print("PASS gold billboard HUD, minimap route dots, popup expiry and removed guides")

Reset()
playerEnv=setmetatable({script_state={},obj=Actor(FVector(0,0,219))},{__index=function(_,k)return Engine[k] or _G[k]end})
Actors.GarenPlayer=playerEnv.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoPlayer.lua","t",playerEnv))()
playerEnv.BeginPlay()
Input(nil,nil,true,810,960)
Equal(playerEnv.script_state.Ranks.Q,1,"new HUD skill icon click allocates point")
Input(nil,nil,true,1385,943)
Equal(playerEnv.script_state.AimAction,"Ward","ward has its own upper right slot")
Input(nil,nil,true,1385,998)
Equal(playerEnv.script_state.AimAction,nil,"recall has a separate lower right slot")
playerEnv.script_state.Inventory={"Sword","Sword","Sword","Sword","Sword"}
playerEnv.script_state.Gold=1000
Input(nil,nil,true,1300,1050);Input({["5"]=true})
Equal(#playerEnv.script_state.Inventory,6,"six item inventory slots")
Input({["5"]=true});Equal(#playerEnv.script_state.Inventory,6,"inventory capacity enforced")
print("PASS reference HUD icon hit regions, ward/recall separation and six item slots")

Input({escape=true})
local ground=playerEnv.obj.Location-FVector(0,0,227)+FVector(100,0,0)
local savedTrace=Engine.LineTrace
Engine.LineTrace=function()return{ImpactPoint=ground,ImpactNormal=FVector(0,0,1)}end
Input({["4"]=true})
assert(Wards.PreviewRange and Wards.PreviewEye,"ward aiming draws range and ghost")
Input(nil,nil,true,600,600)
Equal(#Wards.List,1);Equal(Wards.Charges,1)
Equal(playerEnv.script_state.AimAction,nil)
Equal(#Wards.List[1].Parts,2,"ward has stem and base ring")
Equal(Wards.PreviewEye,nil,"successful placement clears preview")
assert(widgets.MapWard0.X~=-1000,"ward appears on minimap")
ground=playerEnv.obj.Location+FVector(4000,0,-227)
Input({["4"]=true});Input(nil,nil,true,600,600)
Equal(Wards.Charges,1,"invalid placement preserves charge")
Equal(playerEnv.script_state.AimAction,"Ward","invalid placement keeps aiming")
Input(nil,nil,false,0,0,{600,600})
Equal(playerEnv.script_state.AimAction,nil);Equal(Wards.PreviewRange,nil)
Engine.LineTrace=savedTrace
Engine.SetGameValue("GarenDemo.Blue.Alive",0)
local revealed=Wards.List[1].Location+FVector(500,0,0)
assert(V.Visible("Blue",revealed),"ward grants vision while champion is dead")
Wards.Tick(90.1)
assert(not V.Visible("Blue",revealed),"expired ward invalidates vision cache immediately")
print("PASS actual ward input, aiming preview, invalid placement, cancellation, minimap and shared vision")

Engine.SetGameValue("GarenDemo.Blue.Alive",1)
Wards.Init(Engine)
ground=playerEnv.obj.Location-FVector(0,0,227)+FVector(100,0,0)
assert(Wards.Place(playerEnv.obj,ground));assert(Wards.Place(playerEnv.obj,ground))
Wards.Tick(180)
Equal(Wards.Charges,2,"long frames replenish all elapsed charges")
Wards.Tick(40)
assert(Wards.Place(playerEnv.obj,ground))
Equal(Wards.ReadyAt,Wards.Clock+90,"spending a full stock starts a fresh recharge")
Wards.Tick(89);Equal(Wards.Charges,1)
Wards.Tick(1.1);Equal(Wards.Charges,2)
local navBackup=Engine.FindNavPath
Engine.FindNavPath=function(at)return "PartialPath",{at+FVector(1000,0,0)}end
assert(not Wards.Place(playerEnv.obj,ground),"unwalkable target is rejected")
Equal(Wards.Charges,2)
Engine.FindNavPath=navBackup
Engine.SetGameValue("GarenDemo.Blue.Alive",0)
assert(not Wards.Place(playerEnv.obj,ground),"dead champion cannot place wards")
Wards.Clear()
print("PASS ward recharge catch-up, full-stock timer reset, nav validation and dead-state rejection")

local MinionNavigation=Require("Content/Scripts/GarenDemoMinionNavigation.lua")
local probe=Actor(FVector(0,0,-10000))
local queries={}
local navEnv=setmetatable({obj=probe,FindNavPath=function(goal)
	local from=probe.Location-FVector(0,0,225)
	queries[#queries+1]={From=from,Goal=goal}
	return "Success",{from,FVector(300,250,15),FVector(700,250,15),goal}
end},{__index=_G})
assert(loadfile("MyProject/Content/Scripts/GarenDemoNavQuery.lua","t",navEnv))()
navEnv.BeginPlay()
local laneUnit={Actor=Actor(FVector(0,0,15))}
local laneGoal=FVector(1000,0,15)
for frame=1,200 do
	MinionNavigation.Move(laneUnit,laneGoal,0.05,frame*0.05,160)
	local p=laneUnit.Actor.Location
	assert(not (p.x>400 and p.x<600 and math.abs(p.y)<100),"minion must go around building rectangle")
	if (p-laneGoal):Length()<1 then break end
end
Near(laneUnit.Actor.Location,laneGoal)
Near(queries[1].From,FVector(0,0,15))
Near(probe.Location,FVector(0,0,-10000))
local savedPosition=laneUnit.Actor.Location
navEnv.EndPlay()
MinionNavigation.Stop(laneUnit)
MinionNavigation.Move(laneUnit,laneGoal+FVector(500,0,0),1,20,500)
Near(laneUnit.Actor.Location,savedPosition)
MinionNavigation.Register(function()return "NoPath",nil end)
MinionNavigation.Stop(laneUnit)
MinionNavigation.Move(laneUnit,laneGoal+FVector(500,0,0),1,21,500)
Near(laneUnit.Actor.Location,savedPosition)
MinionNavigation.Register(function()return "NoNavigationData",nil end)
MinionNavigation.Stop(laneUnit)
MinionNavigation.Move(laneUnit,laneGoal+FVector(500,0,0),1,22,500)
Near(laneUnit.Actor.Location,savedPosition)
MinionNavigation.Register(function(from,goal)return "PartialPath",{from,from+FVector(0,200,0)}end)
MinionNavigation.Stop(laneUnit)
MinionNavigation.Move(laneUnit,laneGoal+FVector(500,0,0),1,23,500)
Near(laneUnit.Actor.Location,savedPosition+FVector(0,200,0))
MinionNavigation.Register(function()error("query failure")end)
-- Probe errors restore the query actor too.
navEnv.FindNavPath=function()error("test nav error")end
navEnv.BeginPlay()
local result=MinionNavigation.Find(FVector(50,60,0),FVector(100,100,0))
Equal(result,"Error");Near(probe.Location,FVector(0,0,-10000))
navEnv.EndPlay()
print("PASS minion nav detour, per-minion query origin, probe restoration, partial path and no-path stop")
Reset()
M.Disabled=true
local walking=NewMinion("Blue",FVector(0,0,0))
walking.Kind="Melee";walking.Goal=FVector(1000,0,0)
walking.Route={walking.Goal,FVector(3000,0,0)};walking.RouteIndex=1
walking.NextAttack=1000;walking.Forward=FVector(1,0,0)
walking.Graph.AttackAt=-100
MinionNavigation.Register(function(from,goal)return "Success",{from,FVector(300,250,0),FVector(700,250,0),goal}end)
for _=1,80 do
	M.Tick(0.05)
	local p=walking.Actor.Location
	assert(not (p.x>400 and p.x<600 and math.abs(p.y)<100),"actual minion tick follows nav detour")
	if p.x>650 then break end
end
assert(walking.Actor.Location.x>650 and walking.Actor.Location.y>100)
MinionNavigation.Register(function()return "NoPath",nil end)
MinionNavigation.Stop(walking)
local held=walking.Actor.Location
M.Tick(0.5)
assert(math.abs(walking.Actor.Location.x-held.x)<0.01 and math.abs(walking.Actor.Location.y-held.y)<0.01)
MinionNavigation.Query=nil
print("PASS actual minion update uses nav route and stops when its path disappears")
Reset()
local Spawned={}
local originalMesh,originalSkeletal=Engine.SpawnMesh,Engine.SpawnSkeletalMesh
Engine.SpawnMesh=function(path,at,...)
	if path:find("LaneMinions") then Spawned[#Spawned+1]=at end
	return originalMesh(path,at,...)
end
Engine.SpawnSkeletalMesh=function(path,at,...)
	if path:find("SiegeMinion") then Spawned[#Spawned+1]=at end
	return originalSkeletal(path,at,...)
end
MinionNavigation.Register(function()return "Error",nil end)
M.Tick(5.1);Equal(#M.List,0,"no minion spawned without a validated exit path")
Equal(#M.PendingSpawns,12)
MinionNavigation.Register(function(from,goal)return "Success",{from,goal}end)
M.Tick(0.7);Equal(#M.List,12);Equal(#M.PendingSpawns,0,"wave retries when nav query recovers")
M.Clear();M.Tick(30);M.Clear();M.Tick(30)
Equal(#M.List,14,"siege wave also leaves nexus")
for _,at in ipairs(Spawned) do
	for _,nexus in pairs(Layout.Nexuses) do
		assert(FVector(at.x-nexus.Location.x,at.y-nexus.Location.y,0):Length()>nexus.Radius+300,"spawn outside nexus footprint")
	end
end
Engine.SpawnMesh,Engine.SpawnSkeletalMesh=originalMesh,originalSkeletal
print("PASS minion exit validation, deferred wave retry and all spawn slots outside both nexuses")

Reset()
local botEnv=setmetatable({script_state={},obj=Actor(FVector(0,0,219))},{__index=function(_,k)return Engine[k] or _G[k]end})
Actors.GarenBot=botEnv.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoBot.lua","t",botEnv))()
botEnv.BeginPlay()
local guarded=Structure("Blue","Turret")
local hero,heroActor=NewChampion("Blue")
heroActor.Location=guarded.Location+FVector(200,0,225)
botEnv.obj.Location=guarded.Location+FVector(T.Range+500,0,225)
botEnv.Tick(1.1)
Equal(botEnv.script_state.Mode,"HoldTurret");Equal(botEnv.script_state.AttackTarget,false,"no champion dive")
botEnv.obj.Location=guarded.Location+FVector(T.Range+100,0,225)
botEnv.script_state.NextThink=1000
botEnv.script_state.EmoteAt=0
botEnv.Tick(0.01)
Equal(botEnv.script_state.Mode,"EvadeTurret","proactive retreat before turret aggro even during emote")
assert(botEnv.script_state.AvoidTowerUntil>0)
print("PASS bot avoids protected champion, reserves turret margin and interrupts idle/emote to retreat")

Reset()
local killer=NewChampion("Blue")
local victim,victimActor,victimState=NewChampion("Red")
for streak=1,5 do
	Engine.SetGameValue("GarenDemo.Red.PendingChampionHit",1)
	Engine.SetGameValue("GarenDemo.Red.PendingTrueDamage",99999)
	victim.Tick(0.01)
	Equal(Values["GarenDemo.Blue.KillStreak"],streak)
	local message=Floating.Message
	if streak==1 then assert(message:find("선취점")) end
	if streak==3 then assert(message:find("학살")) end
	if streak==5 then assert(message:find("미쳐 날뛰고 있습니다")) end
	Floating.Announce("아직 준비되지 않았습니다.",1)
	Equal(Floating.Message,message,"cooldown notice cannot replace kill announcement")
	victim.Tick(6.1)
end
Engine.SetGameValue("GarenDemo.Blue.PendingChampionHit",1)
Engine.SetGameValue("GarenDemo.Blue.PendingTrueDamage",99999)
killer.Tick(0.01)
Equal(Values["GarenDemo.Blue.KillStreak"],0)
assert(Floating.Message:find("연속 킬 차단"))
print("PASS first blood, kill streak escalation, shutdown, streak reset and announcement priority without camera shake")
MinionNavigation.Query=nil
local function CombatBot(EnemyHP,Distance)
	Reset()
	local Hero,ActorHero,StateHero=NewChampion("Blue")
	StateHero.HP=EnemyHP;Hero.Tick(0.01)
	ActorHero.Location=FVector(0,0,225)
	local Env=setmetatable({script_state={},obj=Actor(FVector(Distance,0,225))},{__index=function(_,k)return Engine[k] or _G[k]end})
	Actors.GarenBot=Env.obj
	assert(loadfile("MyProject/Content/Scripts/GarenDemoBot.lua","t",Env))()
	Env.BeginPlay()
	Env.obj.Location=FVector(Distance,0,225)
	local State=Env.script_state
	State.Level=6;State.Ranks={Q=2,W=1,E=2,R=1};State.SkillPoints=0
	Env.OnReload()
	return Env,Hero,StateHero
end
local smart,player,playerState=CombatBot(200,500)
smart.Tick(0.15)
Equal(smart.script_state.Mode,"Execute");assert(smart.script_state.RReadyAt>0,"immediate lethal R")
smart,player,playerState=CombatBot(250,500)
assert(player.Learn("W"));assert(player.CastW());player.Tick(0.01)
smart.Tick(0.15)
assert(not smart.script_state.RReadyAt or smart.script_state.RReadyAt<=0,"do not waste R into visible shield")
smart,player,playerState=CombatBot(200,1100)
local traceSaved=Engine.LineTrace
Engine.LineTrace=function(from,to)return{ImpactPoint=FVector(from.x,from.y,-8),ImpactNormal=FVector(0,0,1)}end
smart.Tick(0.15)
assert(smart.script_state.FlashReadyAt>0 and smart.script_state.RReadyAt>0,"flash R execute")
Engine.LineTrace=traceSaved
smart,player,playerState=CombatBot(690,700)
smart.script_state.HP=80;smart.Tick(0.15)
Equal(smart.script_state.Mode,"Retreat");assert(not smart.script_state.RReadyAt,"losing fight disengages")
smart,player,playerState=CombatBot(690,5000)
local healthy=NewMinion("Blue",FVector(4700,0,0));healthy.HP=400
local dying=NewMinion("Blue",FVector(4500,0,0));dying.HP=30
smart.Tick(0.15)
Equal(smart.script_state.TargetMinion,dying,"last hit beats closer healthy minion")
local brainChampion=Champion(Engine,smart.obj,smart.script_state,{Team="Red",Enemy="GarenPlayer",Controlled=false})
local brain=Require("Content/Scripts/GarenDemoBotBrain.lua")(Engine,smart.obj,smart.script_state,brainChampion)
local tower=Structure("Blue","Turret")
smart.obj.Location=tower.Location+FVector(T.Range+500,0,225)
assert(not brain.ValidatePath({smart.obj.Location,tower.Location,tower.Location-FVector(T.Range+500,0,0)}),"detour through turret danger rejected")
assert(brain.ValidatePath({smart.obj.Location,smart.obj.Location+FVector(500,0,0)}),"safe withdrawal accepted")
print("PASS actual bot lethal R, shield respect, flash execute, losing-fight retreat, last-hit priority and path risk")

smart,player,playerState=CombatBot(690,5000)
Actors.GarenPlayer.Location=FVector(4000,0,225)
V.Init(Engine,M,T);smart.Tick(0.15)
local remembered=smart.script_state.EnemyMemory.At
Actors.GarenPlayer.Location=FVector(-10000,10000,225);V.Cache={};V.Stamp=nil
smart.Tick(0.15)
Near(smart.script_state.EnemyMemory.At,remembered)
assert(not smart.script_state.AttackTarget,"lost vision clears champion pursuit")
smart.script_state.Level=18;smart.script_state.SkillPoints=12;smart.OnReload();smart.Tick(0.15)
Equal(smart.script_state.Ranks.Q,5);Equal(smart.script_state.Ranks.E,5)
Equal(smart.script_state.Ranks.W,5);Equal(smart.script_state.Ranks.R,3)
print("PASS bot cannot track hidden movement and allocates all 18 skill points legally")

smart,player,playerState=CombatBot(690,300)
smart.Tick(0.15)
assert(not smart.script_state.EReadyAt,"do not spin before available AA Q reset")
smart.Tick(0.12)
assert(smart.script_state.AttackWindupUntil>smart.script_state.Clock)
Advance(0.36);player.Tick(0.01);smart.Tick(0.36)
assert(smart.script_state.QReadyAt>0,"Q resets attack after first hit")
assert(not smart.script_state.EReadyAt,"Q attack precedes E")
smart.Tick(0.13);Advance(0.36);player.Tick(0.01);smart.Tick(0.36)
assert(smart.script_state.Spinning,"E follows empowered Q hit")
smart,player,playerState=CombatBot(690,700)
playerState.Ranks.R=1;playerState.Level=6
-- 플레이어의 레벨/랭크를 전투 모듈에 반영한다.
player.Reload();assert(player.CastR());player.Tick(0.01)
smart.Tick(0.15)
assert(smart.script_state.WUntil>smart.script_state.Clock,"visible enemy R telegraph triggers W shield")
print("PASS actual AA Q E sequence and proactive W against visible R windup")

Reset()
local view=Require("Content/Scripts/GarenDemoStructureHUD.lua")(Engine)
local viewState={}
view.Create(viewState)
local enemyTower=Structure("Red","Turret")
local blueActor=Actor(enemyTower.Location+FVector(800,0,225));Actors.GarenPlayer=blueActor
Engine.SetGameValue("GarenDemo.Blue.Alive",1)
view.Update(viewState);Equal(viewState.TurretDangerRing,nil,"no range ring before tower targets player")
T.Tick(0.01);view.Update(viewState)
assert(viewState.TurretDangerRing,"player targeted: danger ring appears")
Near(viewState.TurretDangerRing.Location,enemyTower.Location+FVector(0,0,72))
assert(math.abs(viewState.TurretDangerRing.Scale.x-T.Range*2/100)<0.01,"range matches combat radius")
local ring=viewState.TurretDangerRing
blueActor.Location=enemyTower.Location+FVector(T.Range+600,0,225)
view.Update(viewState);Equal(viewState.TurretDangerRing,nil);assert(ring.Destroyed)
T.Damage(enemyTower,750);view.Update(viewState)
Equal(widgets.SBar1Fill.Percent,0.75,"structure health uses actual HP")
assert(not enemyTower.Label,"no numeric structure health labels")
T.Damage(enemyTower,99999);view.Update(viewState)
Equal(widgets.SBar1.X,-1000,"destroyed structure bar hidden")
print("PASS numeric-free structure HP bars, destruction hide and player-aggro-only turret range ring")
MinionNavigation.Query=nil
smart,player,playerState=CombatBot(690,1000)
smart.script_state.Level=1;smart.script_state.Ranks={Q=1,W=0,E=0,R=0};smart.script_state.SkillPoints=0
smart.OnReload()
smart.script_state.QReadyAt=8;smart.script_state.DReadyAt=180
for _=1,12 do
	smart.Tick(0.13)
	assert(smart.script_state.Mode~="Retreat" and smart.script_state.Mode~="Regen","healthy equal fight must not repeatedly flee during cooldowns")
end
assert(smart.script_state.AttackTarget,"healthy bot maintains pressure")
print("PASS healthy equal-level bot maintains aggression with Q on cooldown")

Reset();M.Disabled=true
local projected=NewMinion("Blue",FVector(0,0,0))
projected.Kind="Melee";projected.Goal=FVector(1000,0,0);projected.Route={projected.Goal,FVector(2000,0,0)}
projected.RouteIndex=1;projected.NextAttack=100;projected.Forward=FVector(1,0,0);projected.Graph.AttackAt=-100
MinionNavigation.Register(function(from,goal)return "Success",{from,FVector(goal.x-300,goal.y,goal.z)}end)
M.Tick(1.3);assert(projected.NavReached);Equal(projected.RouteIndex,1)
M.Tick(0.05);Equal(projected.RouteIndex,2,"advance after reaching projected waypoint instead of retrying original forever")

Reset();M.Disabled=true
local cornerTower=Structure("Red","Turret")
local diagonal=FVector(-1,-1,0)/math.sqrt(2)
local surface=T.SurfaceRadius(cornerTower,cornerTower.Location+diagonal*1000)
assert(surface>cornerTower.Radius+150)
local melee=NewMinion("Blue",cornerTower.Location+diagonal*(surface+150))
melee.Kind="Melee";melee.AttackRange=198;melee.AttackDamage=12;melee.NextAttack=0;melee.Graph.AttackAt=-100
local towerHP=cornerTower.HP
M.Tick(0.1);Advance(0.5)
Equal(cornerTower.HP,towerHP-12,"melee attacks building corner from outside its footprint")
print("PASS projected waypoint completion and melee structure corner attack without walking into building")
MinionNavigation.Query=nil
local function CrowdUnit(x,y)
	return {Actor=Actor(FVector(x,y,0)),Kind="Melee"}
end
local follower,leader=CrowdUnit(0,0),CrowdUnit(250,0)
local peers={leader,follower}
MinionNavigation.Register(function(from,goal)return "Success",{from,goal}end)
for frame=1,160 do
	MinionNavigation.Move(follower,FVector(1000,0,0),0.05,100+frame*0.05,300,peers)
	assert(FVector(follower.Actor.Location.x-leader.Actor.Location.x,follower.Actor.Location.y-leader.Actor.Location.y,0):Length()>=142-0.01,"crowd overlap prevented")
end
assert(follower.Actor.Location.x>800,"validated bypass passes stationary front minion")
follower,leader=CrowdUnit(0,0),CrowdUnit(250,0);peers={leader,follower}
MinionNavigation.Register(function(from,goal)
	if math.abs(goal.y)>30 then return "NoPath",nil end
	return "Success",{from,goal}
end)
for frame=1,80 do MinionNavigation.Move(follower,FVector(1000,0,0),0.05,200+frame*0.05,300,peers) end
assert(follower.Actor.Location.x<=108.01 and math.abs(follower.Actor.Location.y)<0.01,"narrow corridor queues without leaving navmesh")
print("PASS minion spacing, validated stationary-unit bypass and narrow-corridor queue")

local xpView=Require("Content/Scripts/GarenDemoExperienceHUD.lua")(Engine)
local xpState={};xpView.Create(xpState)
local ratio=0.5;local xpLevel=3.0
local xpChampion={Level=function()return xpLevel end,XP=function()return ratio*280 end,XPRequired=function()return 280 end}
xpView.Update(xpState,xpChampion)
assert(widgets.ExperienceArc0.Visible and widgets.ExperienceArc31.Visible and not widgets.ExperienceArc32.Visible)
ratio=0;xpView.Update(xpState,xpChampion);assert(not widgets.ExperienceArc0.Visible)
xpLevel=18;xpView.Update(xpState,xpChampion);assert(widgets.ExperienceArc63.Visible)
smart,player,playerState=CombatBot(690,5000)
playerState.HUDWidget=widget;playerState.HUDRefs={};playerState.HUDText={}
HUD.Update(playerState,player)
Equal(widgets.LevelText.Text,"1");Equal(widgets.GoldShopLabel.Text,"상점")
Controls.Init(playerState);Equal(playerState.Keys.Shop,nil);assert(not Controls.Rebind(playerState,"Shop","P"))
Input({P=true});assert(not playerEnv.script_state.ShopOpen,"P no longer opens shop")
print("PASS circular experience fill/reset/max level, integer level text and removal of P shop binding")
MinionNavigation.Query=nil
Reset()
playerEnv=setmetatable({script_state={},obj=Actor(FVector(0,0,225))},{__index=function(_,k)return Engine[k] or _G[k]end})
Actors.GarenPlayer=playerEnv.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoPlayer.lua","t",playerEnv))()
playerEnv.BeginPlay();playerEnv.obj.Location=FVector(0,0,225)
local runtimeBot=setmetatable({script_state={},obj=Actor(FVector(0,0,225))},{__index=function(_,k)return Engine[k] or _G[k]end})
Actors.GarenBot=runtimeBot.obj
assert(loadfile("MyProject/Content/Scripts/GarenDemoBot.lua","t",runtimeBot))()
runtimeBot.BeginPlay()
for wave=1,17 do
	local before=playerEnv.script_state.Level
	for index=1,6 do
		local unit=NewMinion("Red",FVector(0,0,0))
		unit.Kind=index<=3 and "Melee" or "Ranged"
		M.Damage(unit,99999) -- 막타를 치지 않아도 근처에서 경험치를 얻는다.
		playerEnv.Tick(0.01);runtimeBot.Tick(0.01)
	end
	Equal(playerEnv.script_state.Level,before+1,"one normal wave levels up at every level")
end
Equal(playerEnv.script_state.Level,18)
playerEnv.Tick(1.1);runtimeBot.Tick(1.1)
assert(playerEnv.script_state.Clock>1 and runtimeBot.script_state.Clock>1)
assert(widgets.GameClock.Text:find("00:02"),"timer keeps updating after XP gain")
print("PASS actual player and bot updates survive fractional XP fill, 17 waves reach level 18 and timer continues")
Reset()
local attacker,attackerActor,attackState=NewChampion("Blue")
local victim,victimActor=NewChampion("Red")
attackerActor.Location=FVector(0,0,225);victimActor.Location=FVector(200,0,225)
attackState.Speed=600;attackState.LastLocation=FVector(-100,0,225)
attackState.Graph:SetFloat("Speed",600)
assert(attacker.AttackEnemy());attacker.Tick(0.01)
assert(attackState.Graph.Bools.DoAttack1)
-- 엔진처럼 같은 프레임에 여러 전환을 평가해도 Run으로 되돌아가지 않아야 한다.
attackState.Graph:SetFloat("Speed",600)
Equal(attackState.Graph:Step("Run"),"Attack1","first swing survives stale locomotion speed")
Equal(attackState.Graph:Step("Attack1"),"Attack1","attack does not immediately exit to Run")
Advance(0.36);Equal(Values["GarenDemo.Red.PendingDamage"],66,"first hit damage timing preserved")
attacker.StopAttack();attacker.MoveToPoint(FVector(-600,0,0));attacker.Tick(0.05)
assert(attackState.Graph.Bools.AttackMove)
assert(attackState.Graph:Step("Attack1")~="Attack1","explicit move still cancels attack animation")
attackState.NextAttackTime=0
attacker.AttackEnemy();attacker.Tick(0.01)
Equal(attackState.Graph:Step("Respawn"),"Attack2","second attack uses Any State entry")
assert(attacker.Learn("Q"));assert(attacker.CastQ());attacker.Tick(0.01)
Equal(attackState.Graph:Step("RecallFinish"),"Q","Q empowered attack enters from recall finish")
print("PASS first attack Any State entry, no zero-frame Run cancellation, attack alternation, Q and movement cancellation")
smart,player,playerState=CombatBot(690,900)
local originalNav=Engine.FindNavPath
local stalledAt=FVector(smart.obj.Location.x,smart.obj.Location.y,smart.obj.Location.z)
Engine.FindNavPath=function()return "PartialPath",{smart.obj.Location-FVector(0,0,225)}end
for _=1,35 do smart.Tick(0.1) end
assert((smart.script_state.RecoveryCount or 0)>0,"stationary partial path triggers watchdog")
Near(smart.obj.Location,stalledAt)
Engine.FindNavPath=function(goal)
	local from=smart.obj.Location-FVector(0,0,225)
	if math.abs(goal.y)<100 then return "PartialPath",{from} end
	return "Success",{from,goal}
end
for _=1,50 do smart.Tick(0.05) end
assert((smart.obj.Location-stalledAt):Length()>80,"alternative reachable approach resumes pursuit")
Engine.FindNavPath=originalNav
Reset()
local spinner,spinActor,spinState=NewChampion("Red")
local spinEnemy,spinEnemyActor=NewChampion("Blue")
spinActor.Location=FVector(0,0,225);spinEnemyActor.Location=FVector(300,0,225)
assert(spinner.Learn("E"));assert(spinner.AttackEnemy());assert(spinner.CastE())
spinner.MoveToPoint(FVector(300,0,0),50);spinner.Tick(0.1)
assert(spinActor.Location.x>30,"attack target must not clear movement during E")
smart,player,playerState=CombatBot(120,950)
smart.script_state.RReadyAt=100;smart.script_state.EReadyAt=100;smart.script_state.DReadyAt=100
local qTrace=Engine.LineTrace
Engine.LineTrace=function(from,to)return{ImpactPoint=FVector(from.x,from.y,-8),ImpactNormal=FVector(0,0,1)}end
smart.Tick(0.1)
assert(smart.script_state.FlashReadyAt>0 and smart.script_state.QReadyAt>0,"flash Q kill when R and E are unavailable")
Engine.LineTrace=qTrace
print("PASS stalled-path watchdog, alternate approach, uninterrupted E chase and flash Q finisher")

Reset()
local towerHUD=Require("Content/Scripts/GarenDemoStructureHUD.lua")(Engine)
local towerState={};towerHUD.Create(towerState)
local viewedTower=Structure("Red","Turret")
Actors.GarenPlayer=Actor(viewedTower.Location+FVector(900,0,225))
Engine.SetGameValue("GarenDemo.Blue.Alive",1)
V.Init(Engine,M,T)
local sightTrace,projection=Engine.LineTrace,Engine.WorldToHUD
Engine.LineTrace=function(from,to)
	if FVector(to.x-viewedTower.Location.x,to.y-viewedTower.Location.y,0):Length()<viewedTower.Radius then
		return{ImpactPoint=viewedTower.Location+FVector(viewedTower.Radius,0,260)}
	end
end
assert(not V.Visible("Blue",viewedTower.Location),"building self occludes center sight ray")
assert(V.StructureVisible("Blue",viewedTower),"visible building perimeter reveals health bar")
Engine.WorldToHUD=function(at)return 960,at.z>2000 and -100 or 300 end
towerHUD.Update(towerState)
Equal(widgets.SBar1.X,880);Equal(widgets.SBar1.Y,292,"clipped tower head uses visible lower anchor")
Engine.LineTrace,Engine.WorldToHUD=sightTrace,projection
print("PASS enemy structure bars survive self occlusion and offscreen tower head")
MinionNavigation.Query=nil
local duelWins,duelLosses=0,0
local duelTrace=Engine.LineTrace
Engine.LineTrace=function(from,to)return{ImpactPoint=FVector(from.x,from.y,-8),ImpactNormal=FVector(0,0,1)}end
for _,level in ipairs({6,11}) do
	for _,distance in ipairs({300,650,1000}) do
		smart,player,playerState=CombatBot(690,distance)
		local ranks=level==6 and {Q=2,W=1,E=2,R=1} or {Q=3,W=1,E=5,R=2}
		for key,value in pairs(ranks) do smart.script_state.Ranks[key]=value;playerState.Ranks[key]=value end
		playerState.Level=level;smart.script_state.Level=level
		player.Reload();smart.OnReload()
		playerState.HP=player.Stats.MaxHP;smart.script_state.HP=player.Stats.MaxHP
		player.Tick(0.001)
		local inputAt=0
		local previousMode
		for frame=1,700 do
			Advance(0.05);player.Tick(0.05);smart.Tick(0.05)
			if level==6 and distance==650 and smart.script_state.Mode~=previousMode then
				previousMode=smart.script_state.Mode
				print(string.format("TACTIC %.2f %s bot=%.0f player=%.0f",frame*0.05,tostring(previousMode),smart.script_state.HP,player.HP()))
			end
			if player.IsDead() or smart.script_state.Dead then break end
			if frame*0.05>=inputAt then
				inputAt=frame*0.05+0.18
				local gap=player.DistanceToEnemy()
				player.AttackEnemy()
				if player.Ready("Q") and gap<1400 then player.CastQ() end
				if player.Ready("E") and gap<player.Stats.ERadius then player.CastE() end
				if player.Ready("W") and (player.HP()/player.Stats.MaxHP<0.65 or player.EnemySpinning()) then player.CastW() end
				if player.Ready("D") and gap<player.Stats.IgniteRange and player.EnemyHP()/player.EnemyMaxHP()<0.45 then player.CastIgnite() end
				if player.Ready("R") and gap<player.Stats.RRange and player.EnemyHP()/player.EnemyMaxHP()<0.4 then player.CastR() end
			end
		end
		if player.IsDead() and not smart.script_state.Dead then duelWins=duelWins+1
		elseif smart.script_state.Dead then
			duelLosses=duelLosses+1
			print(string.format("DUEL loss level=%d distance=%d opponentHP=%.0f Q=%.2f E=%.2f R=%.2f",level,distance,player.HP(),smart.script_state.QReadyAt or 0,smart.script_state.EReadyAt or 0,smart.script_state.RReadyAt or 0))
		end
	end
end
Engine.LineTrace=duelTrace
print(string.format("DUEL equal stats and ranks vs repeated-combo baseline: bot wins=%d losses=%d unresolved=%d",duelWins,duelLosses,6-duelWins-duelLosses))
assert(duelWins>=4,"bot must beat repeated-combo baseline in majority of equal-stat scenarios")
V.Clear(); T.Clear(); M.Clear()
print("All GarenDemo gameplay tests passed.")
