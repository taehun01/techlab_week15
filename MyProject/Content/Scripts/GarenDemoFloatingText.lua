-- 월드 글자를 HUD에 투영한다. 카메라 각도와 무관하게 항상 화면을 향한다.
local F={List={},Clock=0}
function F.Clear() F.List={};F.Clock=0;F.Message=nil;F.MessagePriority=nil end
function F.Add(Text,Location,Size,Duration,Rise,Color)
	local Entry={Text=Text,Location=Location,Size=math.max(13,math.min(28,(Size or 60)/3.6)),Duration=Duration,Age=0,Rise=(Rise or 0)/3,Color=Color or {1,0.94,0.77}}
	function Entry:IsValid() return not self.Dead end
	function Entry:Destroy() self.Dead=true end
	function Entry:SetText(Value) self.Text=Value end
	F.List[#F.List+1]=Entry
	if #F.List>64 then for I,E in ipairs(F.List) do if E.Duration then table.remove(F.List,I);break end end end
	return Entry
end
function F.Announce(Text,Duration,Priority)
	Priority=Priority or 0
	if F.Message and F.Clock<(F.MessageUntil or 0) and Priority<(F.MessagePriority or 0) then return end
	F.Message=Text;F.MessageUntil=F.Clock+(Duration or 2.5);F.MessagePriority=Priority
end
function F.Tick(dt)
	F.Clock=F.Clock+dt
	for I=#F.List,1,-1 do
		local E=F.List[I];E.Age=E.Age+dt
		if E.Dead or (E.Duration and E.Age>E.Duration) then table.remove(F.List,I) end
	end
	if F.Clock>(F.MessageUntil or 0) then F.Message=nil end
end
return F
