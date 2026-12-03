-- 키 설정과 화면 좌표 변환. 설정 UI는 게임 중 편집 가능하며 세션 동안 유지한다.
local C={}
C.Defaults={Q="Q",W="W",E="E",R="R",D="D",F="F",Stop="S",Attack="A",Recall="B"}
C.Order={"Q","W","E","R","D","F","Stop","Attack","Recall"}
function C.Init(S)
	S.Keys=S.Keys or {}
	S.Keys.Shop=nil
	if S.Rebinding=="Shop" then S.Rebinding=nil end
	for K,V in pairs(C.Defaults) do if not S.Keys[K] then S.Keys[K]=V end end
	if S.QuickCast==nil then S.QuickCast=true end
	if S.AttackOnCursor==nil then S.AttackOnCursor=true end
end
function C.Rebind(S, Action, Key)
	Key=string.upper(Key or "")
	if not C.Defaults[Action] or not Key:match("^[A-Z]$") or Key=="O" then return false end
	for Other,Current in pairs(S.Keys) do
		if Other~=Action and Current==Key then S.Keys[Other]=S.Keys[Action]; break end
	end
	S.Keys[Action]=Key
	return true
end
function C.Screen(S, E, X, Y)
	local W,H=E.GetViewportSize()
	if not W or not H or H<=0 then return nil end
	return X/(H/1080),Y/(H/1080),W/(H/1080),1080
end
function C.MapToWorld(E,X,Y)
	local DX,DY,W,H=C.Screen(nil,E,X,Y)
	if not DX then return nil,false end
	local MX,MY=W-296,H-296
	if DX<MX or DX>MX+280 or DY<MY or DY>MY+280 then return nil,false end
	if DX<MX+4 or DX>MX+276 or DY<MY+4 or DY>MY+276 then return nil,true end
	local U,V=(DX-MX-4)/272,(DY-MY-4)/272
	return FVector(-17500+(1-V)*34000,-18500+U*34000,-8),true
end
return C
