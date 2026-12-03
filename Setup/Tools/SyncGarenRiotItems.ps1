param([switch]$Offline,[string]$Version)
$ErrorActionPreference='Stop'
$repoRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$assetRoot=Join-Path $repoRoot 'MyProject/Content/UI/GarenDemo'
$riotRoot=Join-Path $assetRoot 'Riot'
$cachePath=Join-Path $riotRoot 'items.ko_KR.json'
$mapping=@(
    @{Id='Sword';RiotId='1036';Short='검';Category='Attack';Search='sword long attack'},
    @{Id='Crystal';RiotId='1028';Short='수정';Category='Defense';Search='ruby crystal health'},
    @{Id='Boots';RiotId='1001';Short='장화';Category='Utility';Search='boots speed move'},
    @{Id='Shield';RiotId='1054';Short='방패';Category='Defense';Search='doran shield defense'},
    @{Id='Potion';RiotId='2003';Short='물약';Category='Consumable';Search='potion heal health consumable'}
)
if(-not $Offline){
    if(-not $Version){$Version=(Invoke-RestMethod 'https://ddragon.leagueoflegends.com/api/versions.json')[0]}
    $data=Invoke-RestMethod "https://ddragon.leagueoflegends.com/cdn/$Version/data/ko_KR/item.json"
    New-Item -ItemType Directory -Force -Path $riotRoot|Out-Null
    $cache=[ordered]@{Version=$Version;Source='https://ddragon.leagueoflegends.com';Items=[ordered]@{}}
    foreach($entry in $mapping){
        $item=$data.data.($entry.RiotId);$cache.Items[$entry.RiotId]=$item
        Invoke-WebRequest "https://ddragon.leagueoflegends.com/cdn/$Version/img/item/$($item.image.full)" -OutFile (Join-Path $riotRoot $item.image.full)
    }
    $cache|ConvertTo-Json -Depth 30|Set-Content $cachePath -Encoding utf8
}
$cache=Get-Content $cachePath -Raw|ConvertFrom-Json -AsHashtable
function LuaString([string]$value){ConvertTo-Json -InputObject $value -Compress -EscapeHandling Default}
$rows=[Collections.Generic.List[string]]::new()
$rows.Add('-- Generated from Riot Data Dragon '+$cache.Version+'. Run Setup/Tools/SyncGarenRiotItems.ps1 to refresh.')
$rows.Add('return {')
foreach($entry in $mapping){
    $item=$cache.Items[$entry.RiotId]
    Copy-Item -LiteralPath (Join-Path $riotRoot $item.image.full) -Destination (Join-Path $assetRoot ('Item'+$entry.Id+'.png')) -Force
    $description=[regex]::Replace($item.description,'<stats>.*?</stats>','')
    $description=$description -replace '<br\s*/?>',"`n" -replace '<[^>]+>',''
    $description=[Net.WebUtility]::HtmlDecode($description).Trim() -replace "`n{3,}","`n`n"
    if(-not $description){$description=$item.plaintext}
    $fields=[ordered]@{Id=$entry.Id;RiotId=$entry.RiotId;Version=$cache.Version;Name=$item.name;Short=$entry.Short;Category=$entry.Category;Search=$entry.Search;Description=$description;Cost=$item.gold.total;Sell=$item.gold.sell}
    foreach($pair in @(@('FlatPhysicalDamageMod','Attack'),@('FlatHPPoolMod','Health'),@('FlatMovementSpeedMod','Move'),@('FlatArmorMod','Armor'),@('FlatHPRegenMod','Regen'))){
        if($item.stats[$pair[0]]){$fields[$pair[1]]=$item.stats[$pair[0]]}
    }
    if($entry.Id -eq 'Boots'){$fields.Unique=$true}
    if($entry.Id -eq 'Shield'){$fields.MinionDamage=[double]$item.effect.Effect2Amount;$fields.HitRegenMax=[double]$item.effect.Effect3Amount;$fields.HitRegenDuration=[double]$item.effect.Effect1Amount}
    if($entry.Id -eq 'Potion'){
        $heal=[regex]::Match($item.description,'<healing>(\d+)').Groups[1].Value
        $duration=[regex]::Match($item.description,'(\d+)초').Groups[1].Value
        if(-not $heal -or -not $duration){throw 'Unknown potion tooltip format'}
        $fields.Heal=[int]$heal;$fields.Duration=[int]$duration
    }
    $pairs=foreach($key in $fields.Keys){
        $v=$fields[$key]
        $literal=if($v -is [bool]){$v.ToString().ToLowerInvariant()}elseif($v -is [string]){LuaString $v}else{[Convert]::ToString($v,[Globalization.CultureInfo]::InvariantCulture)}
        "$key=$literal"
    }
    $rows.Add('    { '+($pairs -join ', ')+' },')
}
$rows.Add('}')
$rows|Set-Content (Join-Path $repoRoot 'MyProject/Content/Scripts/GarenDemoRiotItems.lua') -Encoding utf8NoBOM
Write-Output ('Riot Data Dragon '+$cache.Version+' : five item records and original PNGs synchronized.')
