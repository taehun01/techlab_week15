-- Native, click-through HUD for GarenDemo. CreateWidget keeps the player's script context.
-- 위젯 에셋은 Setup/Tools/GenerateGarenHUD.ps1이 만든다 (이름을 바꾸면 양쪽을 같이 고친다).
return function(Ctx)
local HUD = {}
local Skills = { "Q", "W", "E", "R", "D", "F" }
local Balance=Require("Content/Scripts/GarenDemoBalance.lua")
local Controls=Require("Content/Scripts/GarenDemoControls.lua")
local Vision=Require("Content/Scripts/GarenDemoVision.lua")
local Shop=Require("Content/Scripts/GarenDemoShop.lua")
local Floating=Require("Content/Scripts/GarenDemoFloatingText.lua")
local Wards=Require("Content/Scripts/GarenDemoWards.lua")
local Structures=Require("Content/Scripts/GarenDemoStructureHUD.lua")(Ctx)
local Experience=Require("Content/Scripts/GarenDemoExperienceHUD.lua")(Ctx)

function HUD.Destroy(S)
	Structures.Destroy(S)
	Experience.Destroy(S)
	if S.HUDWidget and S.HUDWidget:IsValid() then
		S.HUDWidget:Destroy()
	end
	S.HUDWidget = nil
	S.HUDRefs = nil
	S.HUDText = nil
	S.HUDNextUpdate = nil
end

function HUD.Create(S)
	HUD.Destroy(S)
	local Widget = Ctx.CreateWidget("Content/UI/GarenDemo/GarenDemoHUD.widget")
	if Widget == nil then
		print("[GarenDemo] HUD asset could not be loaded.")
		return
	end
	S.HUDWidget = Widget
	S.HUDRefs = {}
	S.HUDText = {}
	Widget:AddToViewport(20)
	Structures.Create(S)
	Experience.Create(S)
end

local function Find(S, Name)
	local Ref = S.HUDRefs[Name]
	if Ref == nil then
		Ref = S.HUDWidget:Find(Name)
		assert(Ref, "[GarenDemo] HUD widget missing: " .. Name)
		S.HUDRefs[Name] = Ref
	end
	return Ref
end

local function Text(S, Name, Value)
	if S.HUDText[Name] ~= Value then
		Find(S, Name):SetText(Value)
		S.HUDText[Name] = Value
	end
end

local function Value(Team, Name, Default)
	return Ctx.GetGameValue("GarenDemo." .. Team .. "." .. Name, Default)
end

-- C: GarenDemoChampion 객체 (플레이어 가렌)
function HUD.Update(S, C)
	if S.HUDWidget == nil or not S.HUDWidget:IsValid() then return end
	local Now = C.Now()
	local Winner = Ctx.GetGameValue("GarenDemo.Winner", 0)
	-- 종료 시 게임 시간이 멈춰도 마지막 승패 표시는 반드시 갱신한다.
	if Now < (S.HUDNextUpdate or 0) and S.HUDWinner == Winner then return end
	S.HUDWinner = Winner
	S.HUDNextUpdate = Now + 0.05

	-- 쿨타임은 게임 수치를 그대로 써서, 쿨타임을 바꿔도 채움 비율이 맞는다.
	for _, Key in ipairs(Skills) do
		local Remaining = C.Cooldown(Key)
		local Locked=(Key=="Q" or Key=="W" or Key=="E" or Key=="R") and C.Rank(Key)==0
		local Cover = (C.IsDead() or Locked) and 1 or math.min(1, Remaining / C.Stats.Cooldowns[Key])
		Find(S, Key .. "Cooldown"):SetPercent(Cover)
		Text(S, Key .. "Timer", Locked and "-" or (Remaining > 0 and tostring(math.ceil(Remaining)) or ""))
		Text(S,Key.."Key",S.Keys and S.Keys[Key] or Key)
	end
	for _,Key in ipairs({"Q","W","E","R"}) do
		local CanLearn=C.CanLearn(Key)
		Find(S,Key.."LearnFrame").Visible=CanLearn
		Find(S,Key.."LearnFrame"):SetPercent(CanLearn and 1 or 0)
		Find(S,Key.."LearnFrame"):SetColor(0.75+0.2*math.abs(math.sin(Now*3)),0.58,0.2)
		Text(S,Key.."Learn","")
		Find(S,Key.."LearnArrow").Visible=CanLearn
		Text(S,Key.."Rank",string.rep("o",C.Rank(Key))..string.rep(".",(Key=="R" and 3 or 5)-C.Rank(Key)))
	end
	Text(S,"LevelText",string.format("%d",math.floor(C.Level())))
	Text(S,"GoldText",string.format("%d G",math.floor(C.Gold())))
	local MouseX,MouseY=Ctx.GetMousePosition()
	local DX,DY,DW=Controls.Screen(S,Ctx,MouseX or -1000,MouseY or -1000)
	local GoldHovered=DX and not S.SettingsOpen and Shop.HitGold(DX,DY,DW)
	Find(S,"GoldButtonFrame"):SetColor(GoldHovered and 1 or 0.68,GoldHovered and 0.84 or 0.56,GoldHovered and 0.44 or 0.31)
	Text(S,"GoldShopLabel","상점")
	Text(S,"AttackStat",string.format("AD %d",math.floor(C.Stats.AttackDamage)))
	Text(S,"ArmorStat",string.format("AR %d",math.floor(C.Stats.Armor or 38)))
	Text(S,"AttackSpeedStat",string.format("AS %.2f",0.625*(1+(C.Stats.AttackSpeedBonus or 0))))
	Find(S,"Experience").Visible=false
	Text(S,"XPText","")
	Experience.Update(S,C)
	Text(S,"SkillPointsText",C.SkillPoints()>0 and "레벨 업! +"..C.SkillPoints() or "")
	Text(S,"WardCount",tostring(Wards.Charges))
	Text(S,"WardTimer",Wards.Charges<Wards.MaxCharges and tostring(math.ceil(math.max(0,Wards.ReadyAt-Wards.Clock))) or "")
	Find(S,"WardCooldown"):SetPercent(Wards.Charges==0 and math.max(0,math.min(1,(Wards.ReadyAt-Wards.Clock)/Wards.Recharge)) or 0)
	Find(S,"WardActive"):SetPercent(S.AimAction=="Ward" and 1 or 0)
	Text(S,"Announcement",Floating.Message or "")
	local ItemNames={}
	for Index=1,6 do
		local Name="-"
		for _,Item in ipairs(Balance.Items) do if C.Inventory()[Index]==Item.Id then Name=Item.Short end end
		Text(S,"ItemDash"..(Index-1),Name=="-" and "-" or "")
		for _,Item in ipairs(Balance.Items) do Find(S,"Inventory"..(Index-1)..Item.Id).Visible=C.Inventory()[Index]==Item.Id end
		ItemNames[#ItemNames+1]=Index..":"..Name
	end
	local W,H=Ctx.GetViewportSize()
	local DW=W/(H/1080)
	Shop.Init(S)
	Find(S,"ShopPanel"):SetPosition(S.ShopOpen and (DW-Shop.Width)/2 or -2000,S.ShopOpen and Shop.Top or -2000)
	Find(S,"SettingsPanel"):SetPosition(S.SettingsOpen and DW/2-350 or -1000,S.SettingsOpen and 300 or -1000)
	if S.ShopOpen then
		local List=Shop.List(S)
		for Slot=0,4 do
			local Item=Balance.Items[List[Slot+1] or 0]
			for _,Kind in ipairs(Balance.Items) do Find(S,"ShopCatalog"..Slot..Kind.Id).Visible=Item~=nil and Item.Id==Kind.Id end
			Find(S,"ShopCatalogFrame"..Slot).Visible=Item~=nil
			Find(S,"ShopCatalogBack"..Slot).Visible=Item~=nil
			Text(S,"ShopCatalogName"..Slot,Item and Item.Name or "")
			Text(S,"ShopCatalogCost"..Slot,Item and Item.Cost.." G" or "")
			Find(S,"ShopCatalogCost"..Slot):SetColor(0.84,Item and C.Gold()>=Item.Cost and 0.73 or 0.35,0.42)
			Find(S,"ShopCatalogSelected"..Slot):SetPercent(List[Slot+1]==S.ShopSelected and 1 or 0)
		end
		for Slot=0,5 do
			Find(S,"ShopInvSelected"..Slot):SetPercent(S.ShopInventorySlot==Slot+1 and 1 or 0)
			for _,Kind in ipairs(Balance.Items) do Find(S,"ShopInv"..Slot..Kind.Id).Visible=C.Inventory()[Slot+1]==Kind.Id end
		end
		for I,Tab in ipairs(Shop.Tabs) do Find(S,"ShopTabActive"..(I-1)):SetPercent(S.ShopTab==Tab and 1 or 0) end
		for I,Category in ipairs(Shop.Categories) do Find(S,"ShopCategoryActive"..(I-1)):SetPercent(S.ShopCategory==Category and 1 or 0) end
		local Item=Balance.Items[S.ShopSelected]
		for _,Kind in ipairs(Balance.Items) do Find(S,"ShopDetail"..Kind.Id).Visible=Item and Item.Id==Kind.Id end
		Text(S,"ShopSearchText",S.ShopSearch~="" and S.ShopSearch..(S.ShopSearching and "|" or "") or (S.ShopSearching and "입력 중 (영문) |" or "아이템 검색 (영문 이름)"))
		Text(S,"ShopCatalogTitle",S.ShopTab=="Recommended" and "가렌 추천 아이템" or (S.ShopTab=="Consumable" and "소모품" or "기본 아이템"))
		Text(S,"ShopEmpty",#List==0 and "검색 결과가 없습니다" or "")
		Text(S,"ShopDetailName",Item.Name)
		Text(S,"ShopDetailCost",Item.Cost.." G")
		Text(S,"ShopDetailStats",Shop.Stats(Item))
		Text(S,"ShopDetailDescription",Shop.Wrap(Item.Description))
		local CanBuy,Reason=C.PurchaseStatus(S.ShopSelected)
		Text(S,"ShopStatus",Reason)
		Find(S,"ShopStatus"):SetColor(CanBuy and 0.6 or 0.85,CanBuy and 0.75 or 0.45,0.55)
		Text(S,"ShopBuyText",CanBuy and "구매  "..Item.Cost.." G" or "구매 불가")
		Find(S,"ShopBuyText"):SetColor(CanBuy and 0.94 or 0.45,CanBuy and 0.84 or 0.5,0.6)
		Text(S,"ShopGold",math.floor(C.Gold()).." G")
		local Owned=Shop.Item(C.Inventory()[S.ShopInventorySlot or 0])
		Text(S,"ShopSellText",Owned and "판매 +"..(Owned.Sell or math.floor(Owned.Cost*7/10)).." G" or "판매")
		Text(S,"ShopMessage",C.Now()<(S.ShopMessageUntil or 0) and S.ShopMessage or "클릭하여 아이템 확인\n소지품 선택 후 판매할 수 있습니다.")
	end
	for Index,Action in ipairs(Controls.Order) do Text(S,"SettingKey"..(Index-1),Action.."     ["..(S.Keys and S.Keys[Action] or Controls.Defaults[Action]).."]"..(S.Rebinding==Action and "  < 새 키 입력" or "")) end
	Text(S,"SettingKey9","")
	Find(S,"SettingBack9").Visible=false
	Text(S,"QuickCastSetting","빠른 시전: "..(S.QuickCast==false and "끄기 (키 > 좌클릭)" or "켜기").."   |  클릭하여 변경")
	Text(S,"AttackCursorSetting","공격 이동 우선: "..(S.AttackOnCursor==false and "내 위치" or "커서 근처").."   |  클릭하여 변경")
	if S.Keys then
		Text(S,"BKey",S.Keys.Recall)
	end
	local QActive = C.QEmpowered()
	Find(S, "QActive"):SetPercent(QActive and 1 or 0)
	Find(S, "WActive"):SetPercent(C.WActive() and 1 or 0)
	Find(S, "EActive"):SetPercent(C.IsSpinning() and 1 or 0)
	Text(S, "MoveStat", string.format("MS %d", math.floor((S.CurrentMoveSpeed or C.Stats.MoveSpeed) / C.Stats.Scale + 0.5)))
	Text(S, "KDAStat", string.format("%d / %d", Value("Blue", "Kills", 0), Value("Blue", "Deaths", 0)))
	Text(S, "GameClock", string.format("대결  %02d:%02d", math.floor(Now / 60), math.floor(Now % 60)))

	-- 내 체력
	local MaxHP = C.Stats.MaxHP
	local HP = math.max(0, math.min(MaxHP, C.HP()))
	Find(S, "PlayerHealth"):SetPercent(HP / MaxHP)
	Text(S, "PlayerHealthText", C.IsDead() and "사망" or string.format("%d / %d", math.floor(HP + 0.5), MaxHP))

	-- 적 봇
	local EnemyMax = C.EnemyMaxHP()
	local EnemyHP = math.max(0, math.min(EnemyMax, C.EnemyHP()))
	local Visible=C.VisibleEnemy()
	Find(S, "TargetHealth"):SetPercent(Visible and EnemyHP / EnemyMax or 0)
	Text(S, "TargetHealthText", Visible and string.format("%d / %d", math.floor(EnemyHP + 0.5), math.floor(EnemyMax)) or "시야 밖")
	Text(S, "TargetName", Visible and "적 가렌 (봇)" or "적 가렌  |  시야 없음")
	Text(S, "TargetDamage", string.format("처치 %d / 사망 %d", Value("Red", "Kills", 0), Value("Red", "Deaths", 0)))

	-- 가운데 큰 글자: 부활까지 남은 시간
	Text(S, "RespawnText", Winner > 0 and (Winner == 1 and "승리!" or "패배")
		or (C.IsDead() and string.format("부활까지 %d초", math.ceil(C.RespawnIn())) or ""))

	-- 귀환(B): 슬롯에는 남은 시간, HUD 위에는 작은 글씨와 진행 막대
	local Recalling = C.IsRecalling()
	local RecallLeft = C.RecallIn()
	Find(S, "BCooldown"):SetPercent(C.IsDead() and 1 or 0)
	Find(S, "BActive"):SetPercent(Recalling and 1 or 0)
	Text(S, "BTimer", Recalling and tostring(math.ceil(RecallLeft)) or "")
	Text(S, "RecallText", Recalling and string.format("귀환 중  %.1f초", RecallLeft) or "")
	Find(S, "RecallBar"):SetPercent(Recalling and (1.0 - RecallLeft / C.Stats.RecallDuration) or 0)
end

---------------------------------------------------------------------------
-- 월드를 따라가는 표시 (매 프레임): 머리 위 롤 체력바, 미니언 체력바, 미니맵 점
-- 위젯은 화면 밖(-1000)에 만들어 두고 WorldToHUD로 구한 위치로 옮긴다. 화면 크기와 상관없이 같은 픽셀 크기다.
---------------------------------------------------------------------------
local Hidden = -1000.0
local ChampionLift = 330.0      -- 캡슐 중심에서 머리 위까지(cm). 낮으면 바가 캐릭터를 가린다
local MinionLift = 300.0        -- 미니언 발에서 위까지(cm)
local BarW, BarH = 134.0, 36.0
-- 미니맵: Minimap.png가 덮는 월드 범위 (위=+X, 오른쪽=+Y). 이미지는 패널 안 (4,4)에서 272x272
local MapX0, MapY0, MapSize, MapPixels, MapInset = -17500.0, -18500.0, 34000.0, 272.0, 4.0

local function Place(S, Name, X, Y)
	Find(S, Name):SetPosition(X, Y)
end

local function MapPoint(Location)
	local U = (Location.y - MapY0) / MapSize
	local V = 1.0 - (Location.x - MapX0) / MapSize
	U = math.max(0.0, math.min(1.0, U))
	V = math.max(0.0, math.min(1.0, V))
	return MapInset + U * MapPixels, MapInset + V * MapPixels
end

-- Prefix: "PBar"(나) / "EBar"(적). 잔상 비율은 S[Prefix .. "Trail"]에 둔다
local function UpdateChampionBar(S, Prefix, Actor, bAlive, HP, MaxHP, Level, Name, DeltaTime, Now, LastHit)
	if Actor == nil or not bAlive then
		Place(S, Prefix, Hidden, Hidden)
		S[Prefix .. "Trail"] = nil
		return
	end
	local X, Y = Ctx.WorldToHUD(Actor.Location + FVector(0, 0, ChampionLift))
	if X == nil then
		Place(S, Prefix, Hidden, Hidden)
		return
	end
	Place(S, Prefix, X - BarW * 0.5, Y - BarH)
	local Fraction = math.max(0.0, math.min(1.0, HP / MaxHP))
	local Trail = S[Prefix .. "Trail"]
	if Trail == nil or Fraction >= Trail then
		Trail = Fraction
	elseif Now - LastHit > 0.35 then
		Trail = math.max(Fraction, Trail - 0.8 * DeltaTime) -- 맞고 잠깐 뒤 천천히 줄어드는 잔상
	end
	S[Prefix .. "Trail"] = Trail
	Find(S, Prefix .. "Fill"):SetPercent(Fraction)
	Find(S, Prefix .. "Trail"):SetPercent(Trail)
	Text(S, Prefix .. "Level", string.format("%d",math.floor(Level)))
	Text(S, Prefix .. "Name", Name)
end

local function Level(Team)
	return Ctx.GetGameValue("GarenDemo."..Team..".Level",1)
end

-- Owner: 플레이어 가렌 액터, Minions: GarenDemoMinions 표
function HUD.UpdateWorld(S, C, Owner, Minions, DeltaTime)
	if S.HUDWidget == nil or not S.HUDWidget:IsValid() then return end
	Structures.Update(S)
	local Now = C.Now()
	-- 월드 텍스트를 화면 좌표에 투영하므로 기울거나 뒤집히지 않는다.
	for Index=0,63 do
		local Entry=Floating.List[Index+1]
		local X,Y
		if Entry then X,Y=Ctx.WorldToHUD(Entry.Location) end
		if Entry and X and Y and not Entry.Dead then
			local Rise=Entry.Duration and Entry.Rise*Entry.Age/Entry.Duration or 0
			Text(S,"WorldFloat"..Index,Entry.Text)
			Place(S,"WorldFloat"..Index,X-220,Y-18-Rise)
			local Color=Entry.Color
			local Alpha=Entry.Duration and math.min(1,(Entry.Duration-Entry.Age)/0.2) or 1
			Find(S,"WorldFloat"..Index):SetColor(Color[1],Color[2],Color[3],math.max(0,Alpha))
		else Place(S,"WorldFloat"..Index,Hidden,Hidden) end
	end
	local Route=C.Route and C.Route() or {}
	local RouteSlot=0
	for I=2,#Route do
		local AX,AY=MapPoint(Route[I-1]);local BX,BY=MapPoint(Route[I])
		local Gap=math.sqrt((BX-AX)^2+(BY-AY)^2)
		local Steps=math.max(1,math.ceil(Gap/3))
		for Step=1,Steps do
			if RouteSlot>=100 then break end
			local T=Step/Steps
			Place(S,"MapRoute"..RouteSlot,AX+(BX-AX)*T-1,AY+(BY-AY)*T-1)
			RouteSlot=RouteSlot+1
		end
	end
	for I=RouteSlot,99 do Place(S,"MapRoute"..I,Hidden,Hidden) end
	for I=0,1 do
		local Ward=Wards.List[I+1]
		if Ward then local X,Y=MapPoint(Ward.Location);Place(S,"MapWard"..I,X-3,Y-3)
		else Place(S,"MapWard"..I,Hidden,Hidden) end
	end

	-- 머리 위 체력바
	UpdateChampionBar(S, "PBar", Owner, not C.IsDead(), C.HP(), C.Stats.MaxHP, Level("Blue"), "가렌",
		DeltaTime, Now, C.LastDamagedAt())
	local Enemy = C.Enemy()
	local EnemyHP = C.EnemyHP()
	if S.EnemyLastHP and EnemyHP < S.EnemyLastHP - 0.5 then
		S.EnemyHitAt = Now
	end
	S.EnemyLastHP = EnemyHP
	UpdateChampionBar(S, "EBar", Enemy, C.VisibleEnemy(), EnemyHP, C.EnemyMaxHP(), Level("Red"), "적 가렌",
		DeltaTime, Now, S.EnemyHitAt or -100)

	-- 미니언 체력바와 미니맵 점 (최대 6)
	local Slot = 0
	S.MinionColors = S.MinionColors or {}
	for _, Minion in ipairs(Minions and Minions.List or {}) do
		if Slot >= 32 then break end
		if Minions.Alive(Minion) and (Minion.Team=="Blue" or Vision.Visible("Blue",Minion.Actor.Location)) then
			local Location = Minion.Actor.Location
			local Bar = "MBar" .. Slot
			local Dot = "MapMinion" .. Slot
			if S.MinionColors[Slot] ~= Minion.Team then
				S.MinionColors[Slot] = Minion.Team
				local R, G, B = 0.29, 0.55, 0.88
				if Minion.Team ~= "Blue" then R, G, B = 0.78, 0.22, 0.18 end
				Find(S, Bar .. "Fill"):SetColor(R, G, B)
				Find(S, Dot):SetColor(R, G, B)
			end
			local X, Y = Ctx.WorldToHUD(Location + FVector(0, 0, MinionLift))
			if X then
				Place(S, Bar, X - 31, Y - 8)
			else
				Place(S, Bar, Hidden, Hidden)
			end
			Find(S, Bar .. "Fill"):SetPercent(math.max(0.0, Minion.HP / (Minion.MaxHP or Minions.MaxHP)))
			local MX, MY = MapPoint(Location)
			Place(S, Dot, MX - 3, MY - 3)
			Slot = Slot + 1
		end
	end
	for Index = Slot, 31 do
		Place(S, "MBar" .. Index, Hidden, Hidden)
		Place(S, "MapMinion" .. Index, Hidden, Hidden)
	end

	-- 미니맵 가렌 아이콘 (테두리 색으로 편 구분)
	local function MapChampion(Name, Actor, bAlive)
		if Actor == nil or not bAlive then
			Place(S, Name, Hidden, Hidden)
			Place(S, Name .. "Ring", Hidden, Hidden)
			return
		end
		local MX, MY = MapPoint(Actor.Location)
		Place(S, Name .. "Ring", MX - 10, MY - 10)
		Place(S, Name, MX - 8, MY - 8)
	end
	MapChampion("MapEnemy", Enemy, C.VisibleEnemy())
	MapChampion("MapPlayer", Owner, not C.IsDead())
end

return HUD
end
