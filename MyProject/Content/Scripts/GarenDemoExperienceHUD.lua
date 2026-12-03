return function(E)
local X={}
function X.Destroy(S)
	if S.ExperienceWidget and S.ExperienceWidget:IsValid() then S.ExperienceWidget:Destroy() end
	S.ExperienceWidget=nil;S.ExperienceArcs=nil;S.ExperienceProgress=nil
end
function X.Create(S)
	X.Destroy(S)
	S.ExperienceWidget=E.CreateWidget("Content/UI/GarenDemo/GarenDemoExperience.widget")
	S.ExperienceArcs={}
	if S.ExperienceWidget then S.ExperienceWidget:AddToViewport(21) end
end
function X.Update(S,C)
	if not S.ExperienceWidget or not S.ExperienceWidget:IsValid() then return end
	local Progress=C.Level()>=18 and 1 or math.max(0,math.min(1,C.XP()/math.max(1,C.XPRequired())))
	if Progress==S.ExperienceProgress then return end
	S.ExperienceProgress=Progress
	for I=0,63 do
		local Arc=S.ExperienceArcs[I]
		if not Arc then Arc=S.ExperienceWidget:Find("ExperienceArc"..I);S.ExperienceArcs[I]=Arc end
		local Fill=math.max(0,math.min(1,Progress*64-I))
		Arc.Visible=Fill>0
	end
end
return X
end
