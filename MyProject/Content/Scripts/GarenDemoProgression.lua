-- 챔피언마다 독립적인 성장/소지품. 보상 전달은 GameValue 큐를 사용한다.
local Balance = Require("Content/Scripts/GarenDemoBalance.lua")
return function(S)
	local P = {}
	function P.Init()
		S.Level, S.XP, S.Gold, S.SkillPoints, S.CS = 1, 0, 500, 1, 0
		S.Ranks, S.Inventory = {Q=0,W=0,E=0,R=0}, {}
	end
	-- 일반 웨이브(근접 3×60 + 원거리 3×29)를 전부 받으면 모든 레벨에서 1회 성장한다.
	function P.RequiredXP() return 267 end
	function P.AddXP(Amount)
		S.XP = S.XP + math.max(0, Amount)
		local Levels = 0
		while S.Level < 18 and S.XP >= P.RequiredXP() do
			S.XP = S.XP-P.RequiredXP()
			S.Level, S.SkillPoints, Levels = S.Level+1, S.SkillPoints+1, Levels+1
		end
		if S.Level == 18 then S.XP=0 end
		return Levels
	end
	function P.CanLearn(Key)
		local Rank=S.Ranks[Key]
		if Rank == nil or S.SkillPoints <= 0 then return false end
		if Key == "R" then return Rank < 3 and S.Level >= 6+Rank*5 end
		return Rank < 5 and S.Level >= Rank*2+1
	end
	function P.Learn(Key)
		if not P.CanLearn(Key) then return false end
		S.Ranks[Key], S.SkillPoints = S.Ranks[Key]+1, S.SkillPoints-1
		return true
	end
	function P.Bonus()
		local Out={ Attack=0, Health=0, Move=0, Armor=0, Regen=0, MinionDamage=0, HitRegenMax=0, HitRegenDuration=0 }
		for _, Id in ipairs(S.Inventory) do
			for _, Item in ipairs(Balance.Items) do
				if Item.Id==Id then
					for Stat in pairs(Out) do Out[Stat]=Out[Stat]+(Item[Stat] or 0) end
				end
			end
		end
		return Out
	end
	function P.CanBuy(Index, InFountain, Alive)
		local Item=Balance.Items[Index]
		if not Item then return false,"없는 아이템" end
		if not InFountain or not Alive then return false,"살아 있는 동안 우물에서 구매" end
		if #S.Inventory >= 6 then return false,"소지품이 가득 찼습니다" end
		if S.Gold < Item.Cost then return false,"골드 부족" end
		if Item.Unique then
			for _, Id in ipairs(S.Inventory) do if Id==Item.Id then return false,"이미 보유 중" end end
		end
		return true,"구매 가능"
	end
	function P.Buy(Index, InFountain, Alive)
		local Ok,Reason=P.CanBuy(Index,InFountain,Alive)
		if not Ok then return false,Reason end
		local Item=Balance.Items[Index]
		S.Gold=S.Gold-Item.Cost
		S.Inventory[#S.Inventory+1]=Item.Id
		return true,Item.Name
	end
	function P.Sell(Slot, InFountain, Alive)
		if not InFountain or not Alive then return false,"우물에서 판매" end
		local Id=S.Inventory[Slot]
		for _, Item in ipairs(Balance.Items) do
			if Id==Item.Id then
				S.Gold=S.Gold+(Item.Sell or math.floor(Item.Cost*7/10))
				table.remove(S.Inventory,Slot)
				return true,Item.Name
			end
		end
		return false,"빈 슬롯"
	end
	function P.Consume(Slot, Alive, FullHP, Active)
		if not Alive then return false,"지금은 사용할 수 없습니다" end
		for _,Item in ipairs(Balance.Items) do
			if Item.Id==S.Inventory[Slot] then
				if not Item.Heal then return false,"지속 효과 아이템입니다" end
				if FullHP then return false,"체력이 가득 찼습니다" end
				if Active then return false,"이미 물약으로 회복 중입니다" end
				table.remove(S.Inventory,Slot)
				return true,Item
			end
		end
		return false,"빈 슬롯"
	end
	return P
end
