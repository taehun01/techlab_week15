-- 상점의 레이아웃/검색/선택/입력. HUD 생성기와 같은 디자인 좌표(높이 1080)를 사용한다.
local Balance=Require("Content/Scripts/GarenDemoBalance.lua")
local Shop={Width=1080,Height=690,Top=165}
function Shop.HitGold(X,Y,Width)
	local Left=Width/2-500+738
	return X>=Left and X<=Left+216 and Y>=1033 and Y<=1067
end
Shop.Categories={"All","Attack","Defense","Consumable","Utility"}
Shop.Tabs={"Recommended","All","Consumable"}
function Shop.Init(S)
	S.ShopSelected=S.ShopSelected or 1
	if not Balance.Items[S.ShopSelected] then S.ShopSelected=1 end
	S.ShopTab=S.ShopTab or "All"
	S.ShopCategory=S.ShopCategory or "All"
	S.ShopSearch=S.ShopSearch or ""
end
function Shop.Item(Id)
	for _,Item in ipairs(Balance.Items) do if Item.Id==Id then return Item end end
end
function Shop.Stats(Item)
	local Lines={}
	if Item.Attack then Lines[#Lines+1]="+"..Item.Attack.." 공격력" end
	if Item.Armor then Lines[#Lines+1]="+"..Item.Armor.." 방어력" end
	if Item.Health then Lines[#Lines+1]="+"..Item.Health.." 최대 체력" end
	if Item.Move then Lines[#Lines+1]="+"..Item.Move.." 이동 속도" end
	if Item.Regen then Lines[#Lines+1]="5초당 체력 +"..Item.Regen*5 end
	if Item.Heal then Lines[#Lines+1]="체력 +"..Item.Heal; Lines[#Lines+1]=Item.Duration.."초에 걸쳐 회복" end
	return table.concat(Lines,"\n")
end
function Shop.Wrap(Text,Width)
	local Out,Column={},0
	-- 엔진은 utf8 표준 라이브러리를 열지 않는다. UTF-8 문자 바이트를 그대로 보존한다.
	for Char in Text:gmatch("[%z\1-\127\194-\244][\128-\191]*") do
		local Size=#Char>=3 and 2 or 1
		if Char=="\n" then Column=0
		elseif Column+Size>(Width or 36) then Out[#Out+1]="\n";Column=0 end
		Out[#Out+1]=Char
		if Char~="\n" then Column=Column+Size end
	end
	return table.concat(Out)
end
function Shop.List(S)
	local List={}
	for Index,Item in ipairs(Balance.Items) do
		local Tab=S.ShopTab~="Consumable" or Item.Category=="Consumable"
		if S.ShopTab=="Recommended" then Tab=Item.Id=="Sword" or Item.Id=="Shield" or Item.Id=="Potion" end
		local Category=S.ShopCategory=="All" or Item.Category==S.ShopCategory
		local Query=string.lower(S.ShopSearch or "")
		local Search=Query=="" or string.find(string.lower(Item.Search.." "..Item.Name),Query,1,true)~=nil
		if Tab and Category and Search then List[#List+1]=Index end
	end
	return List
end
function Shop.Result(S,C,Ok,Message)
	S.ShopMessage=Ok and (Message.." 완료") or Message
	S.ShopMessageUntil=C.Now()+3
	S.HUDNextUpdate=nil
end
function Shop.Buy(S,C,Index)
	S.ShopSelected=Index or S.ShopSelected
	local Item=Balance.Items[S.ShopSelected]
	if not Item then return end
	local Ok,Reason=C.PurchaseStatus(S.ShopSelected)
	if not Ok then Shop.Result(S,C,false,Reason); return end
	Ok=C.Buy(S.ShopSelected)
	Shop.Result(S,C,Ok,Ok and Item.Name.." 구매" or "구매할 수 없습니다")
end
function Shop.Sell(S,C)
	local Item=Shop.Item(C.Inventory()[S.ShopInventorySlot or 0])
	if not Item then Shop.Result(S,C,false,"판매할 소지품을 선택하세요"); return end
	local Ok=C.Sell(S.ShopInventorySlot)
	Shop.Result(S,C,Ok,Ok and Item.Name.." 판매" or "우물에서 판매할 수 있습니다")
	if Ok then S.ShopInventorySlot=nil end
end
local function In(X,Y,L,T,W,H) return X>=L and X<=L+W and Y>=T and Y<=T+H end
function Shop.Click(S,C,DX,DY,Width,Right)
	Shop.Init(S)
	local X,Y=DX-(Width-Shop.Width)/2,DY-Shop.Top
	if not In(X,Y,0,0,Shop.Width,Shop.Height) then return end
	local LastItem,LastClick=S.ShopLastItem,S.ShopLastClick
	S.ShopLastItem=nil
	if In(X,Y,1030,8,40,38) then S.ShopOpen=false; S.ShopSearching=false; return end
	S.ShopSearching=In(X,Y,94,78,580,36)
	if S.ShopSearching then S.HUDNextUpdate=nil; return end
	for I,Tab in ipairs(Shop.Tabs) do
		if In(X,Y,84+(I-1)*198,10,186,46) then S.ShopTab=Tab; S.ShopCategory="All"; S.HUDNextUpdate=nil; return end
	end
	for I,Category in ipairs(Shop.Categories) do
		if In(X,Y,12,140+(I-1)*76,58,62) then S.ShopCategory=Category; S.ShopTab="All"; S.HUDNextUpdate=nil; return end
	end
	for Slot,Index in ipairs(Shop.List(S)) do
		if In(X,Y,96+(Slot-1)*116,195,104,128) then
			local Double=LastItem==Index and C.Now()-(LastClick or -10)<0.3
			S.ShopSelected=Index
			S.ShopLastItem,S.ShopLastClick=Index,C.Now()
			if Right or Double then Shop.Buy(S,C,Index) end
			S.HUDNextUpdate=nil
			return
		end
	end
	for I=1,6 do
		if In(X,Y,98+(I-1)*64,575,54,54) then S.ShopInventorySlot=I; S.HUDNextUpdate=nil; return end
	end
	if In(X,Y,744,610,300,46) then Shop.Buy(S,C)
	elseif In(X,Y,444,638,220,34) then Shop.Sell(S,C) end
end
function Shop.Keys(S,C,E)
	Shop.Init(S)
	if S.ShopSearching then
		if E.IsKeyPressed("enter") then S.ShopSearching=false end
		if E.IsKeyPressed("backspace") then S.ShopSearch=string.sub(S.ShopSearch,1,-2) end
		if #S.ShopSearch<28 then
			for Code=65,90 do if E.IsKeyPressed(string.char(Code)) then S.ShopSearch=S.ShopSearch..string.lower(string.char(Code)) end end
			if E.IsKeyPressed("space") then S.ShopSearch=S.ShopSearch.." " end
		end
		S.HUDNextUpdate=nil
		return
	end
	for I=1,#Balance.Items do
		if E.IsKeyPressed(tostring(I)) then
			if not E.IsKeyDown("shift") then Shop.Buy(S,C,I) end
		end
	end
	if E.IsKeyDown("shift") then
		for Slot,Key in ipairs({"1","2","3","5","6","7"}) do if E.IsKeyPressed(Key) then S.ShopInventorySlot=Slot;Shop.Sell(S,C) end end
	end
	if E.IsKeyPressed("enter") then Shop.Buy(S,C) end
end
return Shop
