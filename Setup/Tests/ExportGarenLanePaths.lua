local Vec={};Vec.__index=Vec
function FVector(x,y,z)return setmetatable({x=x,y=y,z=z},Vec)end
function Vec.__add(a,b)return FVector(a.x+b.x,a.y+b.y,a.z+b.z)end
function Vec.__sub(a,b)return FVector(a.x-b.x,a.y-b.y,a.z-b.z)end
function Vec.__mul(a,b)return FVector(a.x*b,a.y*b,a.z*b)end
function Vec.__div(a,b)return FVector(a.x/b,a.y/b,a.z/b)end
function Vec:Length()return math.sqrt(self.x^2+self.y^2+self.z^2)end
local Cache={}
function Require(path)
    if not Cache[path] then Cache[path]=assert(loadfile("MyProject/"..path))() end
    return Cache[path]
end
local Layout=Require("Content/Scripts/GarenDemoLayout.lua")
local T=Require("Content/Scripts/GarenDemoTurrets.lua")
local Output=assert(io.open(assert(arg[1]),"w"))
local function Pair(a,b)Output:write(string.format("%.4f %.4f %.4f %.4f\n",a.x,a.y,b.x,b.y))end
local Lane=Layout.MidLane
for i=1,#Lane-1 do Pair(Lane[i],Lane[i+1])end
Pair(Lane[#Lane],Layout.LaneEnds.Red)
for i=#Lane,2,-1 do Pair(Lane[i],Lane[i-1])end
Pair(Lane[1],Layout.LaneEnds.Blue)
for _,Tower in ipairs(Layout.Turrets)do
    if Tower.Lane=="Mid" then
        local index=Tower.Team=="Blue" and (5-Tower.Tier) or (Tower.Tier+3)
        local From=Lane[index]
        local Away=From-Tower.Location;Away=Away/Away:Length()
        for _,Range in ipairs({198,540,990})do
            Pair(From,Tower.Location+Away*(T.SurfaceRadius(Tower,From)+Range*0.65))
        end
    end
end
Output:close()
