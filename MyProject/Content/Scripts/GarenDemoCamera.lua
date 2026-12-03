-- 기존 SpringArm의 상대 위치만 바꿔 시점 중심을 이동한다. 게임/바인딩 코드는 추가하지 않는다.
local Camera={}
function Camera.Init(E,S,Owner)
	S.CameraArm=E.GetComponentByName("SpringArmComponent")
	S.CameraLocked=true
	S.CameraFocus=Owner.Location
	S.CameraBase=S.CameraBase or (S.CameraArm and S.CameraArm.Location or FVector(0,0,0))
end
function Camera.Focus(S,At,Owner)
	S.CameraLocked=false
	S.CameraFocus=FVector(At.x,At.y,Owner.Location.z)
end
function Camera.Toggle(S,Owner)
	S.CameraLocked=not S.CameraLocked
	if S.CameraLocked then S.CameraFocus=Owner.Location end
end
function Camera.Tick(E,S,Owner,dt)
	local Arm=S.CameraArm
	if not Arm or not Arm:IsValid() then return end
	if S.CameraLocked then S.CameraFocus=Owner.Location
	elseif not S.ShopOpen and not S.SettingsOpen then
		local X,Y=E.GetMousePosition();local W,H=E.GetViewportSize()
		if X and Y and W and H and X>=0 and X<W and Y>=0 and Y<H then
			local DX=(Y<10 and 1 or (Y>H-10 and -1 or 0))*1800*dt
			local DY=(X<10 and -1 or (X>W-10 and 1 or 0))*1800*dt
			S.CameraFocus=S.CameraFocus+FVector(DX,DY,0)
		end
	end
	local Offset=S.CameraFocus-Owner.Location
	local Yaw=math.rad(Owner.Rotation.yaw)
	Arm.Location=S.CameraBase+FVector(Offset.x*math.cos(Yaw)+Offset.y*math.sin(Yaw),-Offset.x*math.sin(Yaw)+Offset.y*math.cos(Yaw),0)
end
function Camera.End(S) if S.CameraArm and S.CameraArm:IsValid() then S.CameraArm.Location=S.CameraBase end end
return Camera
