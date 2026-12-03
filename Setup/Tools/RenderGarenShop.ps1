# Render the actual generated shop widget to a local layout preview without controlling the editor.
param([string]$WidgetName='ShopPanel')
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$renderRepo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$asset=Get-Content (Join-Path $renderRepo 'MyProject/Content/UI/GarenDemo/GarenDemoHUD.widget') -Raw | ConvertFrom-Json -AsHashtable
$shopNode=$asset.Root.Children | Where-Object {$_.Properties.WidgetName -eq $WidgetName}
$paddingTop=if($WidgetName -eq 'ChampionHUD'){60}else{6}
$bitmap=[Drawing.Bitmap]::new([int]$shopNode.Properties.Offsets.Z+12,[int]$shopNode.Properties.Offsets.W+$paddingTop+6)
$graphics=[Drawing.Graphics]::FromImage($bitmap)
$graphics.Clear([Drawing.Color]::FromArgb(4,12,17))
$graphics.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
$graphics.TextRenderingHint=[Drawing.Text.TextRenderingHint]::AntiAliasGridFit
function DrawColor($value) {
    if(-not $value){ return [Drawing.Color]::White }
    return [Drawing.Color]::FromArgb([int]($value.A*255),[int]($value.R*255),[int]($value.G*255),[int]($value.B*255))
}
function DrawWidget($node,[single]$parentX,[single]$parentY) {
    $p=$node.Properties
    if($p.Visibility -eq 1 -or $p.Visibility -eq 2){return}
    $x=$parentX+$p.Offsets.X; $y=$parentY+$p.Offsets.Y; $w=$p.Offsets.Z; $h=$p.Offsets.W
    if($node.Class -eq 'UImage') {
        if($p.TexturePath) {
            $path=Join-Path $renderRepo ('MyProject/Content/'+$p.TexturePath)
            $img=[Drawing.Image]::FromFile($path)
            $graphics.DrawImage($img,[single]$x,[single]$y,[single]$w,[single]$h)
            $img.Dispose()
        } else {
            $brush=[Drawing.SolidBrush]::new((DrawColor $p.ColorAndOpacity))
            $graphics.FillRectangle($brush,[single]$x,[single]$y,[single]$w,[single]$h)
            $brush.Dispose()
        }
    } elseif($node.Class -eq 'UProgressBar') {
        $brush=[Drawing.SolidBrush]::new((DrawColor $p.BackgroundColor))
        $graphics.FillRectangle($brush,[single]$x,[single]$y,[single]$w,[single]$h); $brush.Dispose()
        $brush=[Drawing.SolidBrush]::new((DrawColor $p.FillColorAndOpacity))
        $graphics.FillRectangle($brush,[single]$x,[single]$y,[single]($w*$p.Percent),[single]$h); $brush.Dispose()
    } elseif($node.Class -eq 'UTextBlock' -and $p.Text) {
        $font=[Drawing.Font]::new('Malgun Gothic',[single]$p.FontSize,[Drawing.FontStyle]::Regular,[Drawing.GraphicsUnit]::Pixel)
        $brush=[Drawing.SolidBrush]::new((DrawColor $p.ColorAndOpacity))
        $format=[Drawing.StringFormat]::new()
        $format.Alignment=if($p.Justification -eq 1){[Drawing.StringAlignment]::Center}else{[Drawing.StringAlignment]::Near}
        $format.LineAlignment=[Drawing.StringAlignment]::Center
        $graphics.DrawString([string]$p.Text,$font,$brush,[Drawing.RectangleF]::new($x,$y,$w,$h),$format)
        $format.Dispose(); $brush.Dispose(); $font.Dispose()
    }
    foreach($child in $node.Children){DrawWidget $child $x $y}
}
$shopNode.Properties.Offsets.X=6; $shopNode.Properties.Offsets.Y=$paddingTop
DrawWidget $shopNode 0 0
if($WidgetName -eq 'ChampionHUD'){
    $xpPreview=Get-Content (Join-Path $renderRepo 'MyProject/Content/UI/GarenDemo/GarenDemoExperience.widget') -Raw | ConvertFrom-Json -AsHashtable
    $xpPanel=$xpPreview.Root.Children[0]
    $xpPanel.Properties.Offsets.X=6;$xpPanel.Properties.Offsets.Y=$paddingTop
    foreach($arc in $xpPanel.Children){
        if($arc.Properties.WidgetName -match '^ExperienceArc(\d+)$' -and [int]$Matches[1] -lt 42){$arc.Properties.Visibility=3}
    }
    DrawWidget $xpPanel 0 0
}
$previewDir=Join-Path $renderRepo 'out'
New-Item -ItemType Directory -Force -Path $previewDir | Out-Null
$previewPath=Join-Path $previewDir $(if($WidgetName -eq 'ChampionHUD'){'GarenHUDPreview.png'}else{'GarenShopPreview.png'})
$bitmap.Save($previewPath,[Drawing.Imaging.ImageFormat]::Png)
$graphics.Dispose(); $bitmap.Dispose()
Write-Output $previewPath
