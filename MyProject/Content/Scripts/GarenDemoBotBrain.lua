-- 관측 → 위험 평가 → 처형/교전/파밍/공략/회복. 게임 로직은 전부 Lua에서 처리한다.
return function(E,Owner,S,C)
local B={}
local T=Require("Content/Scripts/GarenDemoTurrets.lua")
local M=Require("Content/Scripts/GarenDemoMinions.lua")
local V=Require("Content/Scripts/GarenDemoVision.lua")
local Layout=Require("Content/Scripts/GarenDemoLayout.lua")
local Balance=Require("Content/Scripts/GarenDemoBalance.lua")
local P=Require("Content/Scripts/GarenDemoBotTactics.lua")
local Stats=C.Stats
local function Gap(A,B) return FVector(A.x-B.x,A.y-B.y,0):Length() end
local function Direction(A,B)
	local D=FVector(B.x-A.x,B.y-A.y,0);local N=D:Length()
	return N>1 and D/N or FVector(1,0,0)
end
local function Mode(Name,Reason) S.Mode=Name;S.DecisionReason=Reason end
local function TowerRoute(A,Z,Margin,Ignored)
	local Best,GapTo=nil,math.huge
	for _,Tower in ipairs(T.List) do
		if Tower.Team=="Blue" and Tower.Kind=="Turret" and T.Alive(Tower) and Tower~=Ignored then
			local D=P.SegmentDistance(A,Z,Tower.Location)
			if D<T.Range+(Margin or 220) and D<GapTo then Best,GapTo=Tower,D end
		end
	end
	return Best
end
local function Escort(Tower)
	if not Tower.Target or not Tower.Target.Minion or not M.Alive(Tower.Target.Minion) then return false end
	local Count,HP=0,0
	for _,Unit in ipairs(M.List) do
		if Unit.Team=="Red" and M.Alive(Unit) and Gap(Unit.Actor.Location,Tower.Location)<=T.Range then Count=Count+1;HP=HP+Unit.HP end
	end
	return Count>=2 and HP>=500 and C.HP()/Stats.MaxHP>=0.65
end
function B.ValidatePath(Points)
	if not Points or #Points==0 then return false end
	local From=C.Feet()
	for _,Tower in ipairs(T.List) do
		if Tower.Team=="Blue" and Tower.Kind=="Turret" and T.Alive(Tower)
			and not (S.AllowedTower==Tower and Escort(Tower) and C.Now()>=(S.AvoidTowerUntil or 0)) then
			local At=From
			for _,Point in ipairs(Points) do
				-- 이미 안에 있으면 가까운 출구로 이탈하는 경로만 허용한다.
				local Minimum=math.min(T.Range+220,Gap(At,Tower.Location)-25)
				if P.SegmentDistance(At,Point,Tower.Location)<Minimum or Gap(Point,Tower.Location)<Minimum then return false end
				At=Point
			end
		end
	end
	return true
end
local function Move(Goal,Name,Radius)
	if Gap(C.Feet(),Goal)<=(Radius or 90) then S.LastMoveResult="Arrived";return true end
	if C.Now()<(S.BotRepathAt or 0) and S.BotGoal and Gap(Goal,S.BotGoal)<160 and C.IsMoving() then return true end
	S.BotGoal=Goal;S.BotRepathAt=C.Now()+0.35
	local Best,BestScore=nil,-math.huge
	local From=C.Feet();local OriginalGap=Gap(From,Goal)
	for _,Offset in ipairs({{0,0},{240,0},{-240,0},{0,240},{0,-240},{400,400},{-400,-400}}) do
		local Candidate=Goal+FVector(Offset[1],Offset[2],0)
		local Status,Points=E.FindNavPath(Candidate,350,350)
		local Last=Points and Points[#Points]
		if Last and (Status=="Success" or Status=="PartialPath") and B.ValidatePath(Points) then
			local Progress=OriginalGap-Gap(Last,Goal)
			-- 부분 경로가 제자리에서 끝나면 성공으로 취급하지 않는다.
			if Gap(From,Last)>35 and (Progress>60 or OriginalGap<300) then
				local Score=Progress-(Status=="PartialPath" and 300 or 0)
				if Score>BestScore then Best,BestScore=Points,Score end
				if Status=="Success" and Gap(Last,Goal)<120 then break end
			end
		end
	end
	if Best and C.FollowPath(Best,Radius or 90) then S.LastMoveResult="Moving";return true end
	S.LastMoveResult="NoProgressPath";S.BotGoal=nil
	return false
end
local function SafeStep(Preferred,Length)
	-- 퇴로 후보도 실제 내비 경로로 검사한다. 벽을 향해 직선 이동하지 않는다.
	local Base=math.atan(Preferred.y,Preferred.x)
	for _,Angle in ipairs({0,0.55,-0.55,1.1,-1.1,1.65,-1.65}) do
		local Goal=C.Feet()+FVector(math.cos(Base+Angle),math.sin(Base+Angle),0)*Length
		if Move(Goal,"Escape",65) then return true end
	end
	C.Stop();return false
end
local function TowerSafety()
	local Threat=T.TargetingChampion("Red")
	local Near=TowerRoute(Owner.Location,Owner.Location,300)
	if not Threat and Near and (not Escort(Near) or C.Now()<(S.AvoidTowerUntil or 0)) then Threat=Near end
	if not Threat then return false end
	C.StopAttack();C.CancelRecall();S.AllowedTower=nil
	if T.TargetingChampion("Red") and C.Ready("W") then C.CastW() end
	Mode("EvadeTurret","포탑 어그로 또는 호위 소멸")
	S.AvoidTowerUntil=C.Now()+3
	if C.Now()>=(S.TowerEvadeRepathAt or 0) then
		S.TowerEvadeRepathAt=C.Now()+0.2
		SafeStep(Direction(Threat.Location,Owner.Location),650)
	end
	return true
end
local function Observe()
	local Enemy=C.Enemy()
	if not Enemy or not C.VisibleEnemy() then return nil end
	local Now=C.Now();local Previous=S.EnemyMemory
	local At=FVector(Enemy.Location.x,Enemy.Location.y,Enemy.Location.z)
	local Velocity=FVector(0,0,0)
	if Previous and Now>Previous.Time and Now-Previous.Time<0.6 then
		Velocity=(At-Previous.At)/(Now-Previous.Time)
		if Velocity:Length()>1200 then Velocity=FVector(0,0,0) end -- 점멸은 이동 예측에서 제외
	end
	local function Read(Key,Default) return E.GetGameValue("GarenDemo.Blue."..Key,Default) end
	local O={Actor=Enemy,At=At,Time=Now,Velocity=Velocity,HP=C.EnemyHP(),MaxHP=C.EnemyMaxHP(),
		Armor=Read("Armor",38),AD=Read("AttackDamage",66),Level=Read("Level",1),
		Shield=Read("Shield",0),W=Read("WActive",0)>0.5,Q=Read("QEmpowered",0)>0.5,Spin=C.EnemySpinning(),
		R=Read("RWindup",0)>0.5,Silenced=Read("SilencedUntil",0)>Now}
	if O.Spin then S.EnemyESeenUntil=Now+5.5 end
	if O.W then S.EnemyWSeenUntil=Now+4 end
	if O.R then S.EnemyRSeenUntil=Now+75 end
	if Previous and Previous.Q and not O.Q then S.EnemyQSeenUntil=Now+2.5 end
	S.EnemyMemory=O
	return O
end
local function Wave(At)
	local Ally,Enemy,DPS=0,0,0
	for _,Unit in ipairs(M.List) do
		if M.Alive(Unit) and Gap(Unit.Actor.Location,At)<1500 and (Unit.Team=="Red" or V.Visible("Red",Unit.Actor.Location)) then
			if Unit.Team=="Red" then Ally=Ally+Unit.HP/450
			else
				Enemy=Enemy+Unit.HP/450
				if Gap(Unit.Actor.Location,Owner.Location)<(Unit.AttackRange or 540)+150 then
					local TargetingBot=Unit.Target and Unit.Target.Kind=="Champion" and Unit.Target.Actor==Owner
					DPS=DPS+(Unit.AttackDamage or 24)/(Unit.AttackInterval or 1.5)*(TargetingBot and 1 or 0.2)
				end
			end
		end
	end
	return Ally,Enemy,DPS
end
local function Plan(O,Distance)
	local _,_,DPS=Wave(Owner.Location)
	local Away=Direction(Owner.Location,O.At)
	local Result=P.Plan({EnemyHP=O.HP,EnemyMaxHP=O.MaxHP,Armor=O.Armor,Shield=O.Shield,EnemyW=O.W,
		EnemyAD=O.AD,EnemyLevel=O.Level,EnemySpinning=O.Spin,EnemyQ=O.Q,EnemyRUnavailable=C.Now()<(S.EnemyRSeenUntil or 0),
		OwnHP=C.HP(),OwnMaxHP=Stats.MaxHP,OwnArmor=Stats.Armor,OwnWActive=C.WActive(),OwnShield=C.Now()<(S.ShieldUntil or 0) and (S.ShieldHP or 0) or 0,
		Distance=Distance,AttackRange=Stats.AttackRange,MoveSpeed=Stats.MoveSpeed,AttackDamage=Stats.AttackDamage,
		AttackInterval=1/(0.625*(1+(Stats.AttackSpeedBonus or 0))),Level=C.Level(),
		QRank=C.Rank("Q"),ERank=C.Rank("E"),RRank=C.Rank("R"),QReady=C.Ready("Q"),QEmpowered=C.QEmpowered(),
		EReady=C.Ready("E"),Spinning=C.IsSpinning(),SpinCount=S.SpinCount or 7,RReady=C.Ready("R"),DReady=C.Ready("D"),WReady=C.Ready("W"),
		FleeSpeed=O.Velocity.x*Away.x+O.Velocity.y*Away.y,MinionDPS=DPS})
	local IgniteTick=(50+20*C.Level())/5
	-- 이미 걸린 점화 한 틱과 궁의 합으로 죽는 적을 엄격한 궁 단독 기준 때문에 놓치지 않는다.
	Result.ExecuteWithBurn=C.Ready("R") and (S.BotIgniteUntil or 0)-C.Now()>1.25 and Result.RDamage+IgniteTick>=O.HP+O.Shield+8
	Result.CanFinishR=Result.ExecuteR or Result.ExecuteWithBurn
	return Result
end
local function Potion()
	if C.HP()/Stats.MaxHP<0.7 and C.PotionIn()<=0 then
		for Slot,Id in ipairs(C.Inventory()) do if Id=="Potion" then C.UseItem(Slot);break end end
	end
end
local function Retreat(O,Passive)
	C.StopAttack();S.AllowedTower=nil
	Mode(Passive and "Regen" or "Retreat",Passive and "패시브 회복을 위한 거리 확보" or "불리한 교전에서 이탈")
	local Distance=O and Gap(Owner.Location,O.At) or math.huge
	if O and Distance<Stats.ERadius*1.5 and (O.Spin or O.Q or C.Now()-C.LastDamagedAt()<0.6) and C.Ready("W") then C.CastW() end
	if O and Distance<1300 and C.Ready("Q") and not Passive then C.CastQ() end
	if O and Distance<900 and C.HP()/Stats.MaxHP<0.22 and C.Ready("F") then
		local Away=Direction(O.At,Owner.Location)
		local Goal=C.Feet()+Away*Stats.FlashRange
		if not TowerRoute(Goal,Goal,300) then C.CastFlash(Away) end
	end
	if Passive then
		if O and Distance<1600 then SafeStep(Direction(O.At,Owner.Location),700) else C.Stop() end
		return
	end
	if C.InFountain() then C.Stop();Mode("Recover","우물 회복");return end
	local SinceDamage=C.Now()-C.LastDamagedAt()
	local _,Enemies=Wave(Owner.Location)
	local LostRecently=not O and S.EnemyMemory and C.Now()-S.EnemyMemory.Time<4
	if Distance>1900 and SinceDamage>2 and Enemies<0.5 and not LostRecently then
		if C.IsRecalling() or C.Recall() then return end
	end
	if O and Distance<1300 then SafeStep(Direction(O.At,Owner.Location),850)
	else Move(C.HomeLocation(),"Retreat",100) end
end
local function Farm(O,Push)
	local Best,Score=nil,-math.huge
	local Hit=Stats.AttackDamage+(Stats.MinionDamage or 0)
	for _,Unit in ipairs(M.List) do
		if Unit.Team=="Blue" and M.Alive(Unit) and V.Visible("Red",Unit.Actor.Location) then
			local Distance=Gap(Owner.Location,Unit.Actor.Location)
			if Distance<1800 and not TowerRoute(Owner.Location,Unit.Actor.Location,300) then
				local Predicted=Unit.HP
				S.FarmSamples=S.FarmSamples or setmetatable({},{__mode="k"})
				local Sample=S.FarmSamples[Unit]
				if Sample and C.Now()>Sample.Time and C.Now()-Sample.Time<1 then
					local Rate=math.max(0,(Sample.HP-Unit.HP)/(C.Now()-Sample.Time))
					Predicted=math.max(0,Unit.HP-math.min(600,Rate)*(0.35+math.max(0,Distance-Stats.AttackRange)/Stats.MoveSpeed))
				end
				S.FarmSamples[Unit]={HP=Unit.HP,Time=C.Now()}
				for _,Ally in ipairs(M.List) do
					if Ally.Team=="Red" and M.Alive(Ally) and Ally.Target and Ally.Target.Minion==Unit then Predicted=Predicted-(Ally.AttackDamage or 12)*0.5 end
				end
				local LastHit=Predicted>0 and Predicted<=Hit
				local Value=(LastHit and 1000 or 0)+(Unit.Kind=="Siege" and 180 or 0)-Distance*0.15-Unit.HP*0.08
				if Unit.Target and Unit.Target.Kind=="Turret" and Unit.Target.Turret.Team=="Red" then Value=Value+350 end
				if O and Gap(O.At,Unit.Actor.Location)<Stats.AttackRange*2 and C.HP()/Stats.MaxHP<0.45 then Value=Value-1500 end
				if Value>Score then Best,Score=Unit,Value end
			end
		end
	end
	if not Best or Score<-1000 then return false end
	S.AllowedTower=nil
	Mode("Farm",Best.HP<=Hit and "막타 우선" or "안전한 미니언 정리")
	if Best.HP>Hit and not Push and O and Gap(Owner.Location,Best.Actor.Location)<=Stats.AttackRange and Best.HP<Hit*1.8 then
		local Helping=false
		for _,Ally in ipairs(M.List) do
			if Ally.Team=="Red" and M.Alive(Ally) and Ally.Target and Ally.Target.Minion==Best then Helping=true;break end
		end
		if not S.FarmWaitAt or S.FarmWaitTarget~=Best then S.FarmWaitAt=C.Now();S.FarmWaitTarget=Best end
		-- 다른 개체가 체력을 깎아 주지 않는 미니언 앞에서 무한 대기하지 않는다.
		if Helping and C.Now()-S.FarmWaitAt<0.3 then C.StopAttack();C.Stop();return true end
	end
	S.FarmWaitAt=nil;S.FarmWaitTarget=nil
	if C.Ready("Q") and Best.Kind=="Siege" and Best.HP>Hit and Best.HP<=Hit+Balance.QDamage[math.max(1,C.Rank("Q"))]+Stats.AttackDamage*0.5 and Gap(Owner.Location,Best.Actor.Location)<Stats.AttackRange then C.CastQ() end
	C.AttackMinion(Best)
	local Count=0
	for _,Unit in ipairs(M.List) do if Unit.Team=="Blue" and M.Alive(Unit) and Gap(Owner.Location,Unit.Actor.Location)<Stats.ERadius*0.85 then Count=Count+1 end end
	if Push and Count>=3 and C.Ready("E") and not C.QEmpowered() then C.CastE() end
	return true
end
local function Defend()
	local Best,Score=nil,-math.huge
	for _,Building in ipairs(T.List) do
		if Building.Team=="Red" and T.Alive(Building) then
			local Attackers=0
			for _,Unit in ipairs(M.List) do
				if Unit.Team=="Blue" and M.Alive(Unit) and Unit.Target and Unit.Target.Turret==Building and V.Visible("Red",Unit.Actor.Location) then Attackers=Attackers+1 end
			end
			local Value=Attackers*200+(1-Building.HP/Building.MaxHP)*300+(Building.Kind=="Nexus" and 1000 or 0)-Gap(Owner.Location,Building.Location)*0.05
			if Attackers>0 and Value>Score then Best,Score=Building,Value end
		end
	end
	if not Best or Gap(Owner.Location,Best.Location)<900 then return false end
	C.StopAttack();S.AllowedTower=nil;Mode("Defend","공격받는 아군 건물 방어")
	return Move(Best.Location,"Defend",500)
end
local function Objective(O)
	local Best,Score=nil,-math.huge
	for _,Tower in ipairs(T.List) do
		if Tower.Team=="Blue" and T.Attackable(Tower) then
			local Escorting=Tower.Kind=="Nexus" or Escort(Tower)
			local Value=(Escorting and 5000 or 0)+(Tower.Kind=="Nexus" and 2500 or 0)-Gap(Owner.Location,Tower.Location)*0.3-(Tower.HP/Tower.MaxHP)*200
			if O and Gap(O.At,Tower.Location)<1700 then Value=Value-2500 end
			if not TowerRoute(Owner.Location,Tower.Location,220,Tower) and Value>Score then Best,Score=Tower,Value end
		end
	end
	if not Best then C.StopAttack();Move(Layout.MidLane[#Layout.MidLane],"Lane",150);Mode("Lane","미드 합류");return end
	local Defender=O and Gap(O.At,Best.Location)<1800
	if (Best.Kind=="Nexus" or Escort(Best)) and C.Now()>=(S.AvoidTowerUntil or 0) and not Defender then
		S.AllowedTower=Best;Mode("Push","호위와 함께 구조물 공략");C.AttackTurret(Best)
		if C.Ready("Q") and Gap(Owner.Location,Best.Location)<Stats.AttackRange+Best.Radius then C.CastQ() end
	else
		S.AllowedTower=nil;C.StopAttack();Mode("HoldTurret","호위 또는 안전한 공략 타이밍 대기")
		local Away=Direction(Best.Location,Owner.Location)
		Move(Best.Location+Away*(T.Range+500),"HoldTurret",90)
	end
end
local function Fight(O,Plan)
	local Distance=Gap(Owner.Location,O.At)
	local Protected=TowerRoute(Owner.Location,O.At,350)
	S.AllowedTower=nil
	-- 점화가 이미 마무리할 적에게 궁/점멸을 중복 사용하지 않는다.
	local IgniteRemaining=math.max(0,(S.BotIgniteUntil or 0)-C.Now())*(50+20*C.Level())/5
	local BurningOut=IgniteRemaining>=O.HP+O.Shield+15
	if not C.IsSpinning() and Distance<=Stats.AttackRange and Plan.QHit>=O.HP+5 and (C.Ready("Q") or C.QEmpowered()) and C.AttackWindupIn()<=0 then
		if not C.QEmpowered() then C.CastQ() end
		C.AttackEnemy();Mode("QExecute","강화 평타로 확정 처치하고 궁 보존");return
	end
	if Plan.CanFinishR and Distance<=Stats.RRange and not BurningOut then
		if Distance<=Stats.AttackRange and C.Ready("Q") and not O.Silenced then
			-- 상대 궁도 들어오는 생존 한계에서는 침묵 연계를 기다리지 않는다.
			if C.HP()/Stats.MaxHP<0.3 or O.R then
				Mode("Execute","역처형 전에 즉시 궁 사용")
				if C.CastR() then S.FinisherUntil=C.Now()+0.65 end
				return
			end
			Mode("SilenceExecute","Q 침묵으로 방어 스킬을 막고 처형")
			C.CastQ();C.AttackEnemy();return
		end
		Mode("Execute","현재 체력과 보호막 기준 궁 처형")
		if C.CastR() then S.FinisherUntil=C.Now()+0.65 end
		return
	end
	if Plan.IgniteFinishes and Distance<=Stats.IgniteRange and not Plan.CanFinishR then
		if C.CastIgnite() then S.BotIgniteUntil=C.Now()+5 end
		Mode("FinishIgnite","점화로 마무리")
		if not Plan.Survives then Retreat(O,false) elseif not Protected then C.AttackEnemy() end
		return
	end
	if Protected then
		C.StopAttack();C.Stop()
		if not Farm(O,true) then
			if Escort(Protected) and C.HP()/Stats.MaxHP>0.75 and O.HP/O.MaxHP<0.45 then
				S.AllowedTower=Protected;C.AttackTurret(Protected);Mode("Push","상대가 포탑 아래에서 회복하는 동안 호위와 공략")
			else
				Mode("HoldTurret","위험 범위 밖에서 웨이브 압박")
				local Away=Direction(Protected.Location,Owner.Location)
				local Side=FVector(-Away.y,Away.x,0)
				local Sign=math.floor(C.Now()/2)%2==0 and 1 or -1
				Move(Protected.Location+Away*(T.Range+500)+Side*(200*Sign),"Zone",75)
			end
		end
		return
	end
	local FlashExecute=Plan.CanFinishR and Distance>Stats.RRange and Distance<=Stats.RRange+Stats.FlashRange-80
	local QAvailable=C.Ready("Q") or C.QEmpowered()
	local FlashCombo=(Plan.QHit>=O.HP+5 or (Plan.Lethal and C.Ready("E"))) and Distance>Stats.AttackRange+150
		and Distance<=Stats.AttackRange+Stats.FlashRange-80 and QAvailable
	if C.Ready("F") and not BurningOut and (FlashExecute or (FlashCombo and C.HP()/Stats.MaxHP>0.5)) and (Plan.Survives or (FlashExecute and C.HP()>100)) then
		local Aim=O.At+O.Velocity*0.12
		local Desired=FlashExecute and Stats.RRange*0.65 or Stats.AttackRange*0.65
		local Length=math.min(Stats.FlashRange,Gap(Owner.Location,Aim)-Desired)
		local Dir=Direction(Owner.Location,Aim);local Landing=C.Feet()+Dir*Length
		if Length>0 and not TowerRoute(Landing,Landing,400) and C.CastFlash(Dir,Length) then
			Mode("FlashExecute",FlashExecute and "점멸 궁 확정 처형" or "점멸 Q 연계 킬각")
			if FlashExecute then if C.CastR() then S.FinisherUntil=C.Now()+0.65 end
			else if not C.QEmpowered() then C.CastQ() end;C.AttackEnemy() end
			return
		end
	end
	local Allies,Enemies=Wave(O.At)
	local Advantage=Plan.Trade+((Allies-Enemies)*35)+(C.HP()/Stats.MaxHP-O.HP/O.MaxHP)*180
	if not O.Spin and C.Now()<(S.EnemyESeenUntil or 0) then Advantage=Advantage+70 end
	if not O.W and C.Now()<(S.EnemyWSeenUntil or 0) then Advantage=Advantage+40 end
	if C.Now()<(S.EnemyQSeenUntil or 0) then Advantage=Advantage+45 end
	local HealthyPressure=C.HP()/Stats.MaxHP>=0.55 and Enemies<=Allies+1.5 and not O.Spin
	local Commit=Plan.Lethal or (Plan.Survives and (Advantage>-80 or HealthyPressure) and C.HP()/Stats.MaxHP>0.38)
	local ReachableExecute=Plan.CanFinishR and Distance<Stats.RRange+180 and Plan.Survives
	if not Commit and not ReachableExecute then
		if C.HP()/Stats.MaxHP<0.34 or not Plan.Survives then Retreat(O,false)
		elseif not Farm(O,false) then Retreat(O,true) end
		return
	end
	if O.Spin and not C.IsSpinning() and not C.Ready("E") and not Plan.Lethal and not Plan.CanFinishR and Distance<Stats.ERadius*1.15 then
		C.StopAttack()
		if C.Ready("W") then C.CastW() end
		if C.Ready("Q") then C.CastQ() end
		SafeStep(Direction(O.At,Owner.Location),440)
		Mode("KiteE","상대 회전을 피하고 종료 직후 재진입")
		return
	end
	Mode(Plan.Lethal and "AllIn" or "Trade",Plan.Lethal and "2초 콤보 처형 및 생존 가능" or "체력과 웨이브 우세 교환")
	if C.Ready("W") and (O.R or (Distance<Stats.ERadius*1.3 and (O.Spin or O.Q or (C.Now()-C.LastDamagedAt()<0.5 and C.HP()/Stats.MaxHP<0.8)))) then C.CastW() end
	if C.Ready("D") and not BurningOut and Plan.Lethal and O.HP>Plan.RDamage+O.Shield and Distance<=Stats.IgniteRange then
		if C.CastIgnite() then S.BotIgniteUntil=C.Now()+5 end
	end
	C.AttackEnemy()
	if C.Ready("Q") and not C.IsSpinning() then
		-- 먼저 평타 적중을 기다렸다가 Q 리셋. 접근할 때는 이속으로 쓴다.
		if Distance>Stats.AttackRange*1.1 and Distance<1500 then C.CastQ()
		elseif Distance<=Stats.AttackRange*1.1 and C.AttackWindupIn()<=0 and C.AttackReadyIn()>0.1 then C.CastQ() end
	end
	if C.IsSpinning() and C.Now()-(S.SpinStarted or C.Now())>1 and Distance>Stats.ERadius and C.Ready("Q") then
		if C.CastE() then C.CastQ() end -- 닿지 않는 회전을 끝내고 Q로 재접근
	end
	if C.Ready("E") and not C.Ready("Q") and not C.QEmpowered() and C.AttackWindupIn()<=0 and Distance<Stats.ERadius*0.98 then C.CastE() end
	if C.IsSpinning() then
		local Aim=O.At+O.Velocity*0.2
		Move(Aim,"SpinFollow",Stats.ERadius*0.3)
	elseif Distance>Stats.AttackRange and O.Velocity:Length()>100 and C.Now()>(S.InterceptAt or 0) then
		S.InterceptAt=C.Now()+0.4
		local Aim=O.At+O.Velocity*math.min(0.45,Distance/Stats.MoveSpeed*0.25)
		Move(Aim,"Intercept",Stats.AttackRange*0.7)
	end
end
function B.BeforeStep()
	if not C.IsDead() and not T.Winner then TowerSafety() end
end
local function Think()
	if C.IsDead() then S.Mode=nil;S.AllowedTower=nil;S.EnemyMemory=nil;S.BotIgniteUntil=nil;return end
	if T.Winner then return end
	if TowerSafety() then return end
	if C.Now()<(S.FinisherUntil or 0) then return end
	if C.Now()<(S.NextThink or 0) then return end
	S.NextThink=C.Now()+0.06
	Potion()
	local O=Observe()
	if O and O.R and C.Ready("W") then C.CastW() end
	if O then S.HiddenStopDone=false
	elseif not S.HiddenStopDone then C.StopAttack();C.Stop();S.HiddenStopDone=true end
	if C.IsRecalling() then
		if not O or Gap(Owner.Location,O.At)>1600 then Mode("Recall","안전 귀환 유지");return end
		C.CancelRecall()
	end
	local HP=C.HP()/Stats.MaxHP
	if C.InFountain() and HP<0.94 and (not O or Gap(Owner.Location,O.At)>Stats.AttackRange*2) then C.StopAttack();C.Stop();Mode("Recover","충분히 회복한 뒤 재진입");return end
	local PlanNow=O and Plan(O,Gap(Owner.Location,O.At))
	S.KillPlan=PlanNow
	if HP<0.25 and not (PlanNow and PlanNow.CanFinishR and Gap(Owner.Location,O.At)<=Stats.RRange) then
		if PlanNow and PlanNow.IgniteFinishes and Gap(Owner.Location,O.At)<=Stats.IgniteRange and C.CastIgnite() then S.BotIgniteUntil=C.Now()+5 end
		Retreat(O,false);return
	end
	if (S.Mode=="Retreat" or S.Mode=="Recall" or S.Mode=="Recover") and HP<0.45 and not (PlanNow and (PlanNow.CanFinishR or PlanNow.Lethal)) then Retreat(O,false);return end
	if O and Gap(Owner.Location,O.At)<2300 then Fight(O,PlanNow);return end
	if HP<0.48 or (not O and C.Gold()>=900 and HP<0.8) then Retreat(O,false);return end
	-- 위협이 사라졌을 때 막타/웨이브를 구조물보다 우선한다.
	if Farm(O,true) then return end
	if Defend() then return end
	Objective(O)
end
function B.Chase(Goal,Radius)
	return Move(Goal,"Chase",Radius) and "Success" or "NoPath"
end
local function RecoverProgress()
	local Best,Distance=nil,math.huge
	for _,Unit in ipairs(M.List) do
		if Unit.Team=="Red" and M.Alive(Unit) and not TowerRoute(Owner.Location,Unit.Actor.Location,220) then
			local D=Gap(Owner.Location,Unit.Actor.Location)
			if D>350 and D<Distance then Best,Distance=Unit,D end
		end
	end
	if Best then
		local Behind=Best.Actor.Location+Direction(Best.Actor.Location,C.HomeLocation())*280
		if Move(Behind,"Escort",120) then return true end
	end
	local Nearest,GapTo=1,math.huge
	for I,Point in ipairs(Layout.MidLane) do
		local D=Gap(Owner.Location,Point)
		if D<GapTo then Nearest,GapTo=I,D end
	end
	if GapTo<550 then Nearest=math.max(1,Nearest-1) end
	local Goal=Layout.MidLane[Nearest]
	local Tower=TowerRoute(Goal,Goal,300)
	if Tower then Goal=Tower.Location+Direction(Tower.Location,Owner.Location)*(T.Range+600) end
	if Move(Goal,"LaneRecovery",130) then return true end
	return SafeStep(Direction(Owner.Location,Goal),450)
end
local function Watchdog()
	local Now=C.Now()
	if C.IsDead() or C.IsRecalling() or T.Winner or (C.InFountain() and C.HP()/Stats.MaxHP<0.94) or Now<(S.FinisherUntil or 0) then
		S.WatchAt=Now;S.WatchPosition=Owner.Location;S.StalledFor=0;return false
	end
	if not S.WatchAt then S.WatchAt=Now;S.WatchPosition=Owner.Location;return false end
	local Elapsed=Now-S.WatchAt
	if Elapsed<0.5 then return false end
	local Target=S.TargetMinion or S.TargetTurret
	local TargetHP=Target and Target.HP
	if not Target and C.VisibleEnemy() then Target=C.Enemy();TargetHP=C.EnemyHP() end
	local DamageProgress=Target and Target==S.WatchTarget and TargetHP and S.WatchTargetHP and TargetHP<S.WatchTargetHP-0.1
	local Travel=Gap(Owner.Location,S.WatchPosition)
	S.WatchAt=Now;S.WatchPosition=FVector(Owner.Location.x,Owner.Location.y,Owner.Location.z)
	S.WatchTarget=Target;S.WatchTargetHP=TargetHP
	if Travel>35 or DamageProgress then S.StalledFor=0;return false end
	S.StalledFor=(S.StalledFor or 0)+Elapsed
	if S.StalledFor<1.8 then return false end
	S.StalledFor=0;S.RecoveryCount=(S.RecoveryCount or 0)+1
	C.StopAttack();C.Stop();S.BotGoal=nil;S.AllowedTower=nil;S.FarmWaitAt=nil
	S.BotRepathAt=0;S.NextThink=Now+0.4
	Mode("RecoverPath","이동과 피해 진행이 없어 경로/웨이브를 다시 선택")
	RecoverProgress()
	return true
end
function B.Tick()
	if not C.IsDead() and not T.Winner then
		if TowerSafety() or Watchdog() then return end
	end
	Think()
end
function B.Shop()
	if not C.InFountain() or C.IsDead() or C.Now()<(S.BotShopAt or 0) then return end
	S.BotShopAt=C.Now()+0.5
	local Counts={};for _,Id in ipairs(C.Inventory()) do Counts[Id]=(Counts[Id] or 0)+1 end
	local Deaths=E.GetGameValue("GarenDemo.Red.Deaths",0)
	local Item
	if not Counts.Shield and C.Gold()>=450 then Item=4
	elseif not Counts.Boots and C.Gold()>=300 then Item=3
	elseif Deaths>=2 and not Counts.Crystal and C.Gold()>=400 then Item=2
	elseif (Counts.Sword or 0)<3 and C.Gold()>=350 then Item=1
	elseif not Counts.Potion and C.Gold()>=50 and #C.Inventory()<6 then Item=5 end
	if Item and #C.Inventory()<6 then C.Buy(Item) end
end
return B
end
