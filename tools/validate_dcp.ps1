<#
.SYNOPSIS
  Structural validation of a DCP folder written by WinDCP.
.DESCRIPTION
  Checks: XML well-formedness, VOLINDEX/ASSETMAP/PKL/CPL cross references, file sizes,
  SHA-1 hashes (base64, as the PKL requires), MXF header partition keys, CPL duration
  consistency and frame rate. Exits with 0 when every check passes, 1 otherwise.
.EXAMPLE
  powershell -File tools\validate_dcp.ps1 "C:\DCP\MyFilm_2K_FLAT_24fps"
#>
param([Parameter(Mandatory = $true)][string]$Folder)

$ErrorActionPreference = 'Stop'
$script:fails = 0
$script:passes = 0
function Check([bool]$ok, [string]$name, [string]$detail = '') {
    if ($ok) { $script:passes++; Write-Host "[PASS] $name" }
    else { $script:fails++; Write-Host "[FAIL] $name $detail" -ForegroundColor Red }
}

if (-not (Test-Path -LiteralPath $Folder -PathType Container)) { Write-Host "[FAIL] folder not found: $Folder"; exit 1 }
$root = (Resolve-Path -LiteralPath $Folder).Path

# ---- 1. Required files --------------------------------------------------------------
# SMPTE packages use ASSETMAP.xml / VOLINDEX.xml, Interop packages ASSETMAP / VOLINDEX.
$interop = (Test-Path -LiteralPath (Join-Path $root 'ASSETMAP')) -and -not (Test-Path -LiteralPath (Join-Path $root 'ASSETMAP.xml'))
$amName = if ($interop) { 'ASSETMAP' } else { 'ASSETMAP.xml' }
$viName = if ($interop) { 'VOLINDEX' } else { 'VOLINDEX.xml' }
$assetmapPath = Join-Path $root $amName
$volindexPath = Join-Path $root $viName
Check (Test-Path -LiteralPath $assetmapPath) "$amName present"
Check (Test-Path -LiteralPath $volindexPath) "$viName present"
$pkl = @(Get-ChildItem -LiteralPath $root -Filter 'PKL_*.xml')
$cpl = @(Get-ChildItem -LiteralPath $root -Filter 'CPL_*.xml')
Check ($pkl.Count -eq 1) 'exactly one PKL' "(found $($pkl.Count))"
Check ($cpl.Count -ge 1) 'at least one CPL' "(found $($cpl.Count))"
if ($pkl.Count -lt 1 -or $cpl.Count -lt 1 -or -not (Test-Path -LiteralPath $assetmapPath)) {
    Write-Host "Result: $script:passes passed, $script:fails failed"; exit 1
}

# ---- 2. XML well-formedness -----------------------------------------------------------
function LoadXml([string]$path) {
    try { $d = New-Object System.Xml.XmlDocument; $d.Load($path); return $d } catch { return $null }
}
$am = LoadXml $assetmapPath
Check ($null -ne $am) "$amName is well-formed XML"
$pklDoc = LoadXml $pkl[0].FullName
Check ($null -ne $pklDoc) 'PKL is well-formed XML'
$cplDoc = LoadXml $cpl[0].FullName
Check ($null -ne $cplDoc) 'CPL is well-formed XML'
Check ($null -ne (LoadXml $volindexPath)) "$viName is well-formed XML"
if ($null -eq $am -or $null -eq $pklDoc -or $null -eq $cplDoc) { Write-Host "Result: $script:passes passed, $script:fails failed"; exit 1 }

function Sha1B64([string]$path) {
    $sha = [System.Security.Cryptography.SHA1]::Create()
    $fs = [System.IO.File]::OpenRead($path)
    try { return [Convert]::ToBase64String($sha.ComputeHash($fs)) } finally { $fs.Dispose(); $sha.Dispose() }
}
function Strip([string]$urn) { return ($urn -replace '^urn:uuid:', '').ToLowerInvariant() }

# ---- 3. ASSETMAP: every chunk exists and has the right length -------------------------
$amNs = New-Object System.Xml.XmlNamespaceManager $am.NameTable
$amNs.AddNamespace('am', $(if ($interop) { 'http://www.digicine.com/PROTO-ASDCP-AM-20040311#' } else { 'http://www.smpte-ra.org/schemas/429-9/2007/AM' }))
$amAssets = @{}
foreach ($asset in $am.SelectNodes('//am:AssetList/am:Asset', $amNs)) {
    $id = Strip $asset.SelectSingleNode('am:Id', $amNs).InnerText
    $chunk = $asset.SelectSingleNode('.//am:Chunk', $amNs)
    $path = $chunk.SelectSingleNode('am:Path', $amNs).InnerText
    $len = [int64]$chunk.SelectSingleNode('am:Length', $amNs).InnerText
    $full = Join-Path $root $path
    $amAssets[$id] = $path
    $exists = Test-Path -LiteralPath $full
    Check $exists "ASSETMAP chunk exists: $path"
    if ($exists) { Check ((Get-Item -LiteralPath $full).Length -eq $len) "ASSETMAP length matches: $path" }
}
$amFiles = @($am.SelectNodes('//am:Chunk/am:Path', $amNs) | ForEach-Object { $_.InnerText })
$extra = @(Get-ChildItem -LiteralPath $root -File | Where-Object { $_.Name -notin @($amName,$viName) -and $_.Name -notin $amFiles })
Check ($extra.Count -eq 0) 'no files outside the ASSETMAP' (($extra | ForEach-Object Name) -join ', ')

# ---- 4. PKL: ids, sizes and hashes match the files -------------------------------------
$pklNs = New-Object System.Xml.XmlNamespaceManager $pklDoc.NameTable
$pklNs.AddNamespace('pk', $(if ($interop) { 'http://www.digicine.com/PROTO-ASDCP-PKL-20040311#' } else { 'http://www.smpte-ra.org/schemas/429-8/2007/PKL' }))
$pklAssets = @{}
foreach ($asset in $pklDoc.SelectNodes('//pk:AssetList/pk:Asset', $pklNs)) {
    $id = Strip $asset.SelectSingleNode('pk:Id', $pklNs).InnerText
    $type = $asset.SelectSingleNode('pk:Type', $pklNs).InnerText
    $hash = $asset.SelectSingleNode('pk:Hash', $pklNs).InnerText
    $size = [int64]$asset.SelectSingleNode('pk:Size', $pklNs).InnerText
    $pklAssets[$id] = $type
    Check ($amAssets.ContainsKey($id)) "PKL asset is listed in ASSETMAP ($type)"
    if ($amAssets.ContainsKey($id)) {
        $file = Join-Path $root $amAssets[$id]
        if (Test-Path -LiteralPath $file) {
            Check ((Get-Item -LiteralPath $file).Length -eq $size) "PKL size matches: $($amAssets[$id])"
            Check ((Sha1B64 $file) -eq $hash) "PKL SHA-1 matches: $($amAssets[$id])"
        }
    }
}

# ---- 5. CPL: every referenced essence is in the PKL; durations and rates are consistent --
$cplNs = New-Object System.Xml.XmlNamespaceManager $cplDoc.NameTable
$cplNs.AddNamespace('cp', $(if ($interop) { 'http://www.digicine.com/PROTO-ASDCP-CPL-20040511#' } else { 'http://www.smpte-ra.org/schemas/429-7/2006/CPL' }))
$reelDurations = @()
$cplRate = $null
foreach ($reel in $cplDoc.SelectNodes('//cp:ReelList/cp:Reel', $cplNs)) {
    $pic = $reel.SelectSingleNode('cp:AssetList/cp:MainPicture', $cplNs)
    $snd = $reel.SelectSingleNode('cp:AssetList/cp:MainSound', $cplNs)
    if ($null -ne $pic) {
        $picId = Strip $pic.SelectSingleNode('cp:Id', $cplNs).InnerText
        Check ($pklAssets.ContainsKey($picId)) "CPL picture is in the PKL"
        Check ($pklAssets[$picId] -eq 'application/mxf') 'CPL picture is an MXF asset'
        $cplRate = $pic.SelectSingleNode('cp:EditRate', $cplNs).InnerText
        $dur = [int64]$pic.SelectSingleNode('cp:Duration', $cplNs).InnerText
        $reelDurations += $dur
    }
    if ($null -ne $snd) {
        $sid = Strip $snd.SelectSingleNode('cp:Id', $cplNs).InnerText
        Check ($pklAssets.ContainsKey($sid)) 'CPL sound is in the PKL'
        $sdur = [int64]$snd.SelectSingleNode('cp:Duration', $cplNs).InnerText
        Check ($sdur -eq $dur) 'sound duration equals picture duration'
    }
}
Check ($reelDurations.Count -gt 0) 'CPL has at least one reel with picture'
Check ($null -ne $cplRate -and $cplRate -match '^\d+ 1$') 'CPL edit rate is an integer rate' "($cplRate)"

# ---- 6. MXF header partition keys (SMPTE 377-1: 06 0E 2B 34 02 05 01 01 0D 01 02 01 ...) ---
foreach ($mxf in @($amAssets.Values | Where-Object { $_ -like '*.mxf' })) {
    $p = Join-Path $root $mxf
    if (-not (Test-Path -LiteralPath $p)) { continue }
    $head = New-Object byte[] 16
    $fs = [System.IO.File]::OpenRead($p)
    try { [void]$fs.Read($head, 0, 16) } finally { $fs.Dispose() }
    $key = ($head[0..12] | ForEach-Object { $_.ToString('X2') }) -join ' '
    Check ($key -eq '06 0E 2B 34 02 05 01 01 0D 01 02 01 01') "MXF header partition key: $mxf" "($key)"
}

Write-Host ''
Write-Host "Result: $script:passes passed, $script:fails failed"
if ($script:fails -gt 0) { exit 1 } else { exit 0 }
