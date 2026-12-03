-- 피해 예측은 게임의 Balance와 같은 수치를 사용한다. 미래 E/점화 피해는 즉시 처형 피해와 분리한다.
local Balance=Require("Content/Scripts/GarenDemoBalance.lua")
local P={}
function P.Plan(A)
	local Physical=100/(100+math.max(0,A.Armor or 38))*(A.EnemyW and 0.7 or 1)
	local Shield=A.Shield or 0
	local HP=A.EnemyHP
	local function Apply(Damage)
		local Block=math.min(Shield,Damage);Shield=Shield-Block
		HP=math.max(0,HP-Damage+Block)
	end
	local RankR=math.max(1,A.RRank)
	local RNow=Balance.RDamage[RankR]+(A.EnemyMaxHP-A.EnemyHP)*Balance.RMissing[RankR]
	local Closing=math.max(0,A.Distance-A.AttackRange)/math.max(100,A.MoveSpeed*(A.QReady and 1.35 or 1)-math.max(0,A.FleeSpeed or 0)*0.7)
	local Contact=math.max(0,2.2-Closing)
	local UsingE=A.EReady or A.Spinning
	local Autos=Contact>0.35 and (A.Spinning and 0 or (UsingE and 1 or math.min(2,1+math.floor(math.max(0,Contact-0.4)/(A.AttackInterval or 1.6))))) or 0
	local Windup=Autos>0 and 0.4 or 0
	if Autos>0 then
		local Raw=Autos*A.AttackDamage
		if A.QReady or A.QEmpowered then
			Raw=Raw+Balance.QDamage[math.max(1,A.QRank)]+A.AttackDamage*0.5
			-- 가까이서는 평타 적중 후 Q로 공격 주기를 초기화한다.
			if A.QReady and not A.QEmpowered and A.Distance<=A.AttackRange then Raw=Raw+A.AttackDamage;Windup=0.75 end
		end
		Apply(Raw*Physical)
	end
	if (A.EReady or A.Spinning) and Contact>0.4 then
		local Rank=math.max(1,A.ERank)
		local Ticks=math.min(A.SpinCount or 7,math.floor(math.max(0,Contact-Windup)*(A.SpinCount or 7)/3))
		local Raw=Ticks*(Balance.EDamage[Rank]+(A.Level-1)*0.5+Balance.ERatio[Rank]*A.AttackDamage)
		Apply(Raw*Physical*0.85)
	end
	local Ignite=50+20*A.Level
	local BeforeR=HP
	if A.DReady then Apply(Ignite*0.4) end -- 2초 동안 들어가는 점화만 계산한다.
	if A.RReady and Contact>0 then Apply(Balance.RDamage[RankR]+(A.EnemyMaxHP-HP)*Balance.RMissing[RankR]) end
	local Damage=A.EnemyHP-HP
	local EnemyAD=A.EnemyAD or 66
	-- 상대도 같은 접근 시간과 공격 주기로 계산한다. 멀리서 평타 4대를 맞는 것으로 가정하지 않는다.
	local EnemyContact=math.max(0,2.2-math.max(0,A.Distance-A.AttackRange)/math.max(100,A.MoveSpeed))
	local EnemyAutos=EnemyContact>0.35 and (1+math.floor(math.max(0,EnemyContact-0.4)/(A.EnemyAttackInterval or 1.6))) or 0
	local EnemySkill=A.EnemySpinning and EnemyAD*2.5*math.min(1,EnemyContact/2.2) or (A.EnemyQ and EnemyAD*0.95 or 0)
	local Incoming=(EnemyAD*EnemyAutos+EnemySkill+(A.MinionDPS or 0)*EnemyContact)*100/(100+A.OwnArmor)*(A.OwnWActive and 0.7 or 1)
	if not A.EnemyRUnavailable and (A.EnemyLevel or 1)>=6 and A.OwnHP/A.OwnMaxHP<0.5 then Incoming=Incoming+150+(A.OwnMaxHP-A.OwnHP)*0.25 end
	Incoming=math.max(0,Incoming-(A.OwnShield or 0))
	local Buffer=A.WReady and (65+(A.OwnMaxHP-690)*0.12) or 0
	local Survives=A.OwnHP+Buffer>Incoming*0.95+30
	local QRaw=A.AttackDamage*1.5+Balance.QDamage[math.max(1,A.QRank)]
	return { Damage=Damage,Incoming=Incoming,Closing=Closing,Survives=Survives,
		QHit=math.max(0,QRaw*Physical-(A.Shield or 0)),
		ExecuteR=A.RReady and RNow>=A.EnemyHP+(A.Shield or 0)+5,
		RDamage=RNow,IgniteFinishes=A.DReady and Ignite>=A.EnemyHP+(A.Shield or 0)+12,
		Lethal=HP<=0 and BeforeR<A.EnemyHP and Closing<1.8 and Survives,
		Trade=Damage-Incoming,NeedIgnite=A.DReady and BeforeR>0,
	}
end
function P.SegmentDistance(A,B,Point)
	local DX,DY=B.x-A.x,B.y-A.y
	local Length=DX*DX+DY*DY
	local T=Length>0 and math.max(0,math.min(1,((Point.x-A.x)*DX+(Point.y-A.y)*DY)/Length)) or 0
	return FVector(A.x+DX*T-Point.x,A.y+DY*T-Point.y,0):Length()
end
return P
