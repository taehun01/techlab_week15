$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$hudDir=Join-Path $PSScriptRoot '../../MyProject/Content/UI/GarenDemo'
$canvas=[Drawing.Bitmap]::new(1000,176)
$g=[Drawing.Graphics]::FromImage($canvas)
$g.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
$body=[Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#071c22'))
$edge=[Drawing.Pen]::new([Drawing.ColorTranslator]::FromHtml('#a69054'),3)
$inner=[Drawing.Pen]::new([Drawing.ColorTranslator]::FromHtml('#2f5153'),2)
function FramePoly($points){
    $p=[Drawing.PointF[]]@($points|ForEach-Object{[Drawing.PointF]::new($_[0],$_[1])})
    $g.FillPolygon($body,$p);$g.DrawPolygon($edge,$p)
}
FramePoly @(@(2,22),@(122,22),@(136,32),@(136,172),@(2,172))
FramePoly @(@(274,18),@(291,8),@(706,8),@(721,20),@(721,172),@(274,172))
FramePoly @(@(730,8),@(744,18),@(976,18),@(990,8),@(998,8),@(998,172),@(730,172))
$g.DrawRectangle($inner,281,24,433,141)
$g.DrawRectangle($inner,737,25,253,140)
$g.FillEllipse($body,129,15,144,144);$g.DrawEllipse($edge,129,15,144,144)
$g.DrawEllipse($inner,135,21,132,132)
$g.FillEllipse($body,231,130,36,36);$g.DrawEllipse($edge,231,130,36,36)
$canvas.Save((Join-Path $hudDir 'HUDFrame.png'),[Drawing.Imaging.ImageFormat]::Png)
$g.Dispose();$canvas.Dispose();$body.Dispose();$edge.Dispose();$inner.Dispose()
$portrait=[Drawing.Image]::FromFile((Join-Path $hudDir 'Riot/Garen.png'))
$circle=[Drawing.Bitmap]::new(128,128)
$cg=[Drawing.Graphics]::FromImage($circle)
$cg.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
$clip=[Drawing.Drawing2D.GraphicsPath]::new();$clip.AddEllipse(2,2,124,124);$cg.SetClip($clip)
$cg.DrawImage($portrait,0,0,128,128)
$circle.Save((Join-Path $hudDir 'PortraitCircle.png'),[Drawing.Imaging.ImageFormat]::Png)
$clip.Dispose();$portrait.Dispose();$cg.Dispose();$circle.Dispose()
$upgrade=[Drawing.Bitmap]::new(64,46)
$ug=[Drawing.Graphics]::FromImage($upgrade)
$ug.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
$blue=[Drawing.Drawing2D.LinearGradientBrush]::new([Drawing.Rectangle]::new(0,0,64,46),[Drawing.ColorTranslator]::FromHtml('#235b60'),[Drawing.ColorTranslator]::FromHtml('#0a252d'),90)
$ug.FillRectangle($blue,0,0,64,46)
$gold=[Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#e8ca67'))
$border=[Drawing.Pen]::new([Drawing.ColorTranslator]::FromHtml('#dfc47c'),2)
$ug.DrawRectangle($border,1,1,61,43)
foreach($top in @(8,21)){
    $p=[Drawing.PointF[]]@([Drawing.PointF]::new(13,$top+13),[Drawing.PointF]::new(32,$top),[Drawing.PointF]::new(51,$top+13),[Drawing.PointF]::new(45,$top+19),[Drawing.PointF]::new(32,$top+9),[Drawing.PointF]::new(19,$top+19))
    $ug.FillPolygon($gold,$p)
}
$upgrade.Save((Join-Path $hudDir 'SkillUpgrade.png'),[Drawing.Imaging.ImageFormat]::Png)
$blue.Dispose();$gold.Dispose();$border.Dispose();$ug.Dispose();$upgrade.Dispose()

# 초상화 경험치 링. 작은 호 조각을 Lua에서 순서대로 채우므로 추가 바인딩이 필요 없다.
$xpDir=Join-Path $hudDir 'ExperienceRing'
New-Item -ItemType Directory -Force -Path $xpDir | Out-Null
$xpSegments=[Collections.Generic.List[object]]::new()
for($segment=-1;$segment -lt 64;$segment++){
    $xpBitmap=[Drawing.Bitmap]::new(288,288)
    $xpGraphics=[Drawing.Graphics]::FromImage($xpBitmap)
    $xpGraphics.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $xpGraphics.ScaleTransform(2,2)
    $start=-90+$segment*360.0/64
    $sweep=360.0/64+0.15
    $xpPen=[Drawing.Pen]::new([Drawing.ColorTranslator]::FromHtml($(if($segment -lt 0){'#30243f'}else{'#bd75ff'})),5)
    if($segment -lt 0){$xpGraphics.DrawEllipse($xpPen,6,6,132,132)}
    else{$xpGraphics.DrawArc($xpPen,[single]6,[single]6,[single]132,[single]132,[single]$start,[single]$sweep)}
    # 레벨 배지가 링 위를 가리는 부분은 투명하게 비운다.
    $xpGraphics.CompositingMode=[Drawing.Drawing2D.CompositingMode]::SourceCopy
    $xpErase=[Drawing.SolidBrush]::new([Drawing.Color]::Transparent)
    $xpGraphics.FillEllipse($xpErase,101,114,38,38)
    if($segment -lt 0){$xpBitmap.Save((Join-Path $xpDir 'Track.png'),[Drawing.Imaging.ImageFormat]::Png)}
    else{
        $a=$start*[Math]::PI/180;$b=($start+$sweep)*[Math]::PI/180
        $px=@((72+66*[Math]::Cos($a)),(72+66*[Math]::Cos($b)))
        $py=@((72+66*[Math]::Sin($a)),(72+66*[Math]::Sin($b)))
        $sx=[int][Math]::Floor([Math]::Min($px[0],$px[1])-5);$sy=[int][Math]::Floor([Math]::Min($py[0],$py[1])-5)
        $sw=[int][Math]::Ceiling([Math]::Max($px[0],$px[1])+5)-$sx;$sh=[int][Math]::Ceiling([Math]::Max($py[0],$py[1])+5)-$sy
        $crop=$xpBitmap.Clone([Drawing.Rectangle]::new($sx*2,$sy*2,$sw*2,$sh*2),[Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $crop.Save((Join-Path $xpDir ('Arc'+$segment+'.png')),[Drawing.Imaging.ImageFormat]::Png);$crop.Dispose()
        $xpSegments.Add(@{Index=$segment;X=$sx;Y=$sy;Width=$sw;Height=$sh})
    }
    $xpErase.Dispose();$xpPen.Dispose();$xpGraphics.Dispose();$xpBitmap.Dispose()
}
[IO.File]::WriteAllText((Join-Path $xpDir 'Segments.json'),($xpSegments | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
