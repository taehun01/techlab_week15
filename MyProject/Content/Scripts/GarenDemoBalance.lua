-- PC 가렌의 기본 전투 규칙. W 쿨타임은 Riot 25.11 변경값을 기준으로 고정한다.
-- https://www.leagueoflegends.com/en-ph/news/game-updates/patch-25-11-notes/
-- 원작의 룬/치명타/강인함/복잡한 아이템 효과는 이 데모에서 사용하지 않는다.
return {
	Cooldowns = { Q={8,8,8,8,8}, W={22,19.5,17,14.5,12}, E={9,8.25,7.5,6.75,6}, R={120,100,80}, D={180}, F={300} },
	QDamage={30,60,90,120,150}, QSpeedDuration={1,1.65,2.3,2.95,3.6},
	WDuration={2,2.75,3.5,4.25,5}, WShield={65,85,105,125,145},
	EDamage={4,8,12,16,20}, ERatio={0.32,0.34,0.36,0.38,0.40},
	RDamage={150,300,450}, RMissing={0.25,0.30,0.35},
	Items = Require("Content/Scripts/GarenDemoRiotItems.lua"),
}
