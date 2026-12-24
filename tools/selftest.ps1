<#
.SYNOPSIS
  Scripted CLI self-test: converts a test clip with many settings and validates every DCP twice
  (tools\validate_dcp.ps1 for the structure, WinDCP --verify for hashes, MXF essence and the J2K profile).
.DESCRIPTION
  Cases cover 2K/4K, Flat/Scope/Full, 24/25/48 fps, trim, reels, SMPTE and Interop, metadata,
  subtitles with an embedded font, audio routing/gain/delay, crop/range/colour and speed change,
  then a project save/load round trip, the batch runner, --digest and --audio-analyze.
  Exits 0 only if every step passes.
.EXAMPLE
  powershell -File tools\selftest.ps1 -Clip C:\media\test.mp4
#>
param(
    [Parameter(Mandatory = $true)][string]$Clip,
    [string]$Exe = '',
    [string]$Out = (Join-Path $env:TEMP 'WinDCP-selftest'),
    [string]$Font = (Join-Path $env:WINDIR 'Fonts\arial.ttf'),
    # Optional third-party check: DCP-o-matic's verifier (libdcp). Skipped when it is not installed.
    [string]$DcpVerifier = (Join-Path $env:ProgramFiles 'DCP-o-matic 2\bin\dcpomatic2_verify_cli.exe'),
    [switch]$KeepAll
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 leaves $PSScriptRoot empty in parameter defaults when started with -File.
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\Release\WinDCP.exe' }
$Exe = (Resolve-Path $Exe).Path
$validator = Join-Path $PSScriptRoot 'validate_dcp.ps1'
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force -Path $Out | Out-Null

$srt = Join-Path $Out 'sub.srt'
[IO.File]::WriteAllText($srt, "1`r`n00:00:01,000 --> 00:00:03,000`r`nHola mundo`r`nsegunda línea`r`n`r`n2`r`n00:00:04,000 --> 00:00:05,500`r`nSegundo & subtítulo`r`n", (New-Object Text.UTF8Encoding($false)))
$ass = Join-Path $Out 'sub.ass'
[IO.File]::WriteAllText($ass, "[Script Info]`r`nTitle: t`r`n[Events]`r`nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text`r`nDialogue: 0,0:00:01.00,0:00:02.50,Default,,0,0,0,,{\i1}Linea ASS{\i0}\NSegunda`r`n", (New-Object Text.UTF8Encoding($false)))

# name, fps, 2k|4k, flat|scope|full, start, end, reel seconds, subtitle file, extra CLI options
$cases = @(
    @{ n = 'flat2k24';   fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @() },
    @{ n = 'scope2k25';  fps = 25; res = '2k'; cont = 'scope'; st = 0; en = 0; reel = 0; sub = ''; x = @() },
    @{ n = 'full2k48';   fps = 48; res = '2k'; cont = 'full';  st = 0; en = 0; reel = 0; sub = ''; x = @() },
    @{ n = 'flat4k24';   fps = 24; res = '4k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @() },
    @{ n = 'cpu2k24';    fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 3; reel = 0; sub = ''; x = @('--cpu-j2k') },
    @{ n = 'trim2k24';   fps = 24; res = '2k'; cont = 'flat';  st = 1; en = 3; reel = 0; sub = ''; x = @() },
    @{ n = 'reels2k24';  fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 2; sub = ''; x = @() },
    @{ n = 'interop2k24'; fps = 24; res = '2k'; cont = 'flat'; st = 0; en = 0; reel = 0; sub = ''; x = @('--interop') },
    @{ n = 'meta2k24';   fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @('--kind','trailer','--issuer','Test Issuer','--creator','Test Creator','--annotation','Annot','--version-label','v2','--rating-agency','http://www.mpaa.org/2003-ratings','--rating','PG-13','--dcnc') },
    @{ n = 'smpte_sub';  fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = $srt; x = @('--sub-font',$Font,'--sub-size','48','--sub-colour','FFFF00','--sub-lang','es','--sub-offset','0.5') },
    @{ n = 'smpte_ass';  fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = $ass; x = @('--sub-top') },
    @{ n = 'interop_sub'; fps = 24; res = '2k'; cont = 'flat'; st = 0; en = 0; reel = 3; sub = $srt; x = @('--interop','--sub-font',$Font) },
    @{ n = 'audio2k24';  fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @('--gain','-6','--delay','100','--map','1,0,2,3,0,1') },
    @{ n = 'picture2k24'; fps = 24; res = '2k'; cont = 'flat'; st = 0; en = 0; reel = 0; sub = ''; x = @('--crop','40,40,20,20','--range','full','--colour','601') },
    @{ n = 'speed2k25';  fps = 25; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @('--match-speed') },
    @{ n = 'signed2k24'; fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @('--sign'); sig = $true },
    @{ n = 'enc2k24';    fps = 24; res = '2k'; cont = 'flat';  st = 0; en = 0; reel = 0; sub = ''; x = @('--encrypt'); sig = $true },
    @{ n = 'enc_sub_reels'; fps = 24; res = '2k'; cont = 'flat'; st = 0; en = 0; reel = 3; sub = $srt; x = @('--encrypt','--sub-font',$Font); sig = $true },
    @{ n = 'enc4k24';    fps = 24; res = '4k'; cont = 'flat';  st = 0; en = 3; reel = 0; sub = ''; x = @('--encrypt'); sig = $true }
)

function Run-Exe([string[]]$a, [string]$log) {
    $a = $a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    $p = Start-Process -FilePath $Exe -ArgumentList $a -Wait -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    return $p.ExitCode
}

# libdcp (DCP-o-matic) verification: fails on real "Error:" lines; warnings and "Bv2.1 error" best-practice notes are allowed.
$haveLibdcp = Test-Path $DcpVerifier
function Test-Libdcp([string]$folder) {
    if (-not $haveLibdcp) { return $true }
    $lines = & $DcpVerifier -q $folder 2>&1 | ForEach-Object { "$_" }
    $bad = @($lines | Where-Object { $_ -match '^Error:' })
    if ($bad.Count) { Write-Host ("    libdcp: " + $bad[0]) }
    return ($bad.Count -eq 0)
}
function Add-Libdcp([string]$name, [string]$folder) {
    if (-not $haveLibdcp -or -not $folder) { return }
    $ok = Test-Libdcp $folder
    $script:results += [pscustomobject]@{ Case = "$name-dcpomatic-verify"; Convert = $ok; Validate = $true; Verify = $true }
    Write-Host ("[{0}-dcpomatic-verify] {1}" -f $name, $(if ($ok) {'PASS'} else {'FAIL'}))
}

$results = @()
foreach ($c in $cases) {
    $title = "SelfTest_$($c.n)"
    $dir = Join-Path $Out $c.n
    $a = @('--convert', $Clip, $dir, $title, "$($c.fps)", $c.res, $c.cont, "$($c.st)", "$($c.en)", "$($c.reel)")
    if ($c.sub) { $a += $c.sub }
    $a += $c.x
    $log = Join-Path $Out "$($c.n).log"
    $conv = ((Run-Exe $a $log) -eq 0)
    $dcpFolder = Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue | Select-Object -First 1
    $val = $false; $ver = $false
    if ($conv -and $dcpFolder) {
        if ($c.sig) {   # independent XMLDSig check of the CPL and PKL
            $sigOk = $true
            foreach ($doc in @(Get-ChildItem -LiteralPath $dcpFolder.FullName -Filter 'CPL_*.xml') + @(Get-ChildItem -LiteralPath $dcpFolder.FullName -Filter 'PKL_*.xml')) {
                & (Join-Path $PSScriptRoot 'verify_xml_signature.ps1') $doc.FullName *> $null
                if ($LASTEXITCODE -ne 0) { $sigOk = $false }
            }
            $results += [pscustomobject]@{ Case = "$($c.n)-xmldsig"; Convert = $sigOk; Validate = $true; Verify = $true }
            Write-Host ("[{0}-xmldsig] {1}" -f $c.n, $(if ($sigOk) {'PASS'} else {'FAIL'}))
        }
        & $validator $dcpFolder.FullName *> $null
        $val = ($LASTEXITCODE -eq 0)
        $ver = ((Run-Exe @('--verify', $dcpFolder.FullName) "$log.verify") -eq 0)
        Add-Libdcp $c.n $dcpFolder.FullName
    }
    if ($c.n -notin @('flat2k24', 'enc2k24', 'cpu2k24') -and -not $KeepAll) { Remove-Item -Recurse -Force -LiteralPath $dir -ErrorAction SilentlyContinue }   # keep the disk usage small
    $results += [pscustomobject]@{ Case = $c.n; Convert = $conv; Validate = $val; Verify = $ver }
    Write-Host ("[{0}] convert={1} validate={2} verify={3}" -f $c.n, $(if ($conv) {'PASS'} else {'FAIL'}), $(if ($val) {'PASS'} else {'FAIL'}), $(if ($ver) {'PASS'} else {'FAIL'}))
}

# ---- Project round trip + batch ----
$proj = Join-Path $Out 'p1.wdcp'
$projDir = Join-Path $Out 'proj'
$rc1 = Run-Exe @('--convert', $Clip, $projDir, 'ProjTest', '24', '2k', 'flat', '0', '2', '0', '--interop', '--kind', 'short', '--gain', '-3', '--save-project', $proj) (Join-Path $Out 'proj1.log')
$text = if (Test-Path $proj) { Get-Content -Raw $proj } else { '' }
$okSave = ($rc1 -eq 0) -and ($text -match 'standard=1') -and ($text -match 'contentKind=1') -and ($text -match 'gain=-3')
$results += [pscustomobject]@{ Case = 'project-save'; Convert = $okSave; Validate = $true; Verify = $true }
Write-Host ("[project-save] {0}" -f $(if ($okSave) {'PASS'} else {'FAIL'}))

$batchDir = Join-Path $Out 'batch'
$list = Join-Path $Out 'list.txt'
Set-Content -Path $list -Value @("# batch", $proj, $proj) -Encoding utf8
(Get-Content $proj) -replace '^output=.*', "output=$($batchDir.Replace('\', '\\'))" | Set-Content -Path $proj -Encoding utf8
$rcB = Run-Exe @('--batch', $list) (Join-Path $Out 'batch.log')
$okBatch = ($rcB -eq 0) -and ((Get-Content (Join-Path $Out 'batch.log') -Raw) -match 'BATCH: 2 job\(s\), 0 failed')
$results += [pscustomobject]@{ Case = 'batch'; Convert = $okBatch; Validate = $true; Verify = $true }
Write-Host ("[batch] {0}" -f $(if ($okBatch) {'PASS'} else {'FAIL'}))

# ---- Digest tool: must match PowerShell's own SHA-1 ----
$sample = Join-Path $Out 'p1.wdcp'
$mine = ((Run-Exe @('--digest', $sample) (Join-Path $Out 'digest.log')) -eq 0)
$line = (Get-Content (Join-Path $Out 'digest.log') | Select-Object -First 1)
$sha = [Convert]::ToBase64String([Security.Cryptography.SHA1]::Create().ComputeHash([IO.File]::ReadAllBytes($sample)))
$okDig = $mine -and $line.StartsWith($sha)
$results += [pscustomobject]@{ Case = 'digest'; Convert = $okDig; Validate = $true; Verify = $true }
Write-Host ("[digest] {0}" -f $(if ($okDig) {'PASS'} else {'FAIL'}))

# ---- Audio analysis ----
$okAna = ((Run-Exe @('--audio-analyze', $Clip, '-27') (Join-Path $Out 'ana.log')) -eq 0) -and ((Get-Content (Join-Path $Out 'ana.log') -Raw) -match 'Integrated loudness')
$results += [pscustomobject]@{ Case = 'audio-analyze'; Convert = $okAna; Validate = $true; Verify = $true }
Write-Host ("[audio-analyze] {0}" -f $(if ($okAna) {'PASS'} else {'FAIL'}))

# ---- KDM: recipient certificate made by Windows, KDM checked with .NET (signature) and decrypted with its private key ----
$encDcp = Get-ChildItem -LiteralPath (Join-Path $Out 'enc2k24') -Directory | Select-Object -First 1
$rc = New-SelfSignedCertificate -Subject 'CN=SM.selftest.cinema.example, O=cinema.example, OU=cinema.example' -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 -KeyExportPolicy Exportable -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(2)
$cer = Join-Path $Out 'recipient.cer'
Export-Certificate -Cert $rc -FilePath $cer | Out-Null
$kdm = Join-Path $Out 'selftest_kdm.xml'
$kdmRc = Run-Exe @('--kdm', $encDcp.FullName, $cer, '2026-01-01', '2037-01-01', '--out', $kdm) (Join-Path $Out 'kdm.log')
$okKdm = ($kdmRc -eq 0) -and (Test-Path $kdm)
if ($okKdm) {
    & (Join-Path $PSScriptRoot 'verify_xml_signature.ps1') $kdm *> $null
    $okKdm = ($LASTEXITCODE -eq 0)
}
if ($okKdm) {
    # decrypt the key blocks with the recipient's private key (RSA-OAEP, SHA-1) and compare them with the key file
    Add-Type -AssemblyName System.Security
    $rsa = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($rc)
    [xml]$kx = Get-Content -Raw $kdm
    $keyFile = (Get-Content (Join-Path $Out 'enc2k24\*_KEYS.txt') | Where-Object { $_ -like 'key=*' })
    $hexes = $keyFile | ForEach-Object { ($_ -split ' ')[2] }
    $blocks = $kx.GetElementsByTagName('enc:CipherValue')
    $matched = 0
    foreach ($b in $blocks) {
        $pt = $rsa.Decrypt([Convert]::FromBase64String($b.InnerText), [System.Security.Cryptography.RSAEncryptionPadding]::OaepSHA1)
        $k = ($pt[122..137] | ForEach-Object { $_.ToString('x2') }) -join ''
        if (($pt.Length -eq 138) -and ($hexes -contains $k)) { $matched++ }
    }
    $okKdm = ($blocks.Count -ge 2) -and ($matched -eq $blocks.Count)
}
$results += [pscustomobject]@{ Case = 'kdm'; Convert = $okKdm; Validate = $true; Verify = $true }
Write-Host ("[kdm] {0}" -f $(if ($okKdm) {'PASS'} else {'FAIL'}))

# ---- KDM with the cinema's time zone ----
$kdmTz = Join-Path $Out 'selftest_kdm_tz.xml'
$tzRc = Run-Exe @('--kdm', $encDcp.FullName, $cer, '2026-03-01T09:00', '2026-03-08T23:30', '--tz', '-03:30', '--out', $kdmTz) (Join-Path $Out 'kdm_tz.log')
$okTz = ($tzRc -eq 0) -and (Test-Path $kdmTz)
if ($okTz) {
    $txt = Get-Content -Raw $kdmTz
    $okTz = $txt.Contains('<ContentKeysNotValidBefore>2026-03-01T09:00:00-03:30</ContentKeysNotValidBefore>') -and $txt.Contains('<ContentKeysNotValidAfter>2026-03-08T23:30:00-03:30</ContentKeysNotValidAfter>')
    & (Join-Path $PSScriptRoot 'verify_xml_signature.ps1') $kdmTz *> $null
    $okTz = $okTz -and ($LASTEXITCODE -eq 0)
}
$badTz = Run-Exe @('--kdm', $encDcp.FullName, $cer, '2026-03-01', '2026-03-08', '--tz', '+25:00') (Join-Path $Out 'kdm_tz_bad.log')
$okTz = $okTz -and ($badTz -ne 0)
$results += [pscustomobject]@{ Case = 'kdm-timezone'; Convert = $okTz; Validate = $true; Verify = $true }
Write-Host ("[kdm-timezone] {0}" -f $(if ($okTz) {'PASS'} else {'FAIL'}))

# ---- DKDM: keys to WinDCP's own certificate, then a KDM for the cinema from it (keys must match the key file) ----
$dkdm = Join-Path $Out 'selftest_dkdm.xml'
$dkRc = Run-Exe @('--dkdm', $encDcp.FullName, '--out', $dkdm) (Join-Path $Out 'dkdm.log')
$kdm2 = Join-Path $Out 'selftest_kdm_from_dkdm.xml'
$kdRc = if ($dkRc -eq 0) { Run-Exe @('--kdm-from-dkdm', $dkdm, $cer, '2026-01-01', '2037-01-01', '--tz', '+02:00', '--out', $kdm2) (Join-Path $Out 'kdm_from_dkdm.log') } else { 1 }
$okDk = ($dkRc -eq 0) -and ($kdRc -eq 0) -and (Test-Path $kdm2)
if ($okDk) {
    & (Join-Path $PSScriptRoot 'verify_xml_signature.ps1') $kdm2 *> $null
    $okDk = ($LASTEXITCODE -eq 0)
}
if ($okDk) {
    Add-Type -AssemblyName System.Security
    $rsa2 = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($rc)
    [xml]$kx2 = Get-Content -Raw $kdm2
    $keyFile2 = (Get-Content (Join-Path $Out 'enc2k24\*_KEYS.txt') | Where-Object { $_ -like 'key=*' })
    $hexes2 = $keyFile2 | ForEach-Object { ($_ -split ' ')[2] }
    $blocks2 = $kx2.GetElementsByTagName('enc:CipherValue')
    $matched2 = 0
    foreach ($b in $blocks2) {
        $pt = $rsa2.Decrypt([Convert]::FromBase64String($b.InnerText), [System.Security.Cryptography.RSAEncryptionPadding]::OaepSHA1)
        $k = ($pt[122..137] | ForEach-Object { $_.ToString('x2') }) -join ''
        if (($pt.Length -eq 138) -and ($hexes2 -contains $k)) { $matched2++ }
    }
    $okDk = ($blocks2.Count -ge 2) -and ($matched2 -eq $blocks2.Count) -and ((Get-Content -Raw $kdm2).Contains('+02:00</ContentKeysNotValidBefore>'))
}
# a DKDM for somebody else's certificate cannot be opened: the cinema's own KDM is not a DKDM for WinDCP
$notMine = Run-Exe @('--kdm-from-dkdm', $kdm, $cer, '2026-01-01', '2027-01-01', '--out', (Join-Path $Out 'nope.xml')) (Join-Path $Out 'dkdm_bad.log')
$okDk = $okDk -and ($notMine -ne 0)
Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($rc.Thumbprint)" -ErrorAction SilentlyContinue
$results += [pscustomobject]@{ Case = 'dkdm'; Convert = $okDk; Validate = $true; Verify = $true }
Write-Host ("[dkdm] {0}" -f $(if ($okDk) {'PASS'} else {'FAIL'}))

$ffmpegPath = Join-Path (Join-Path (Join-Path (Join-Path $PSScriptRoot '..') 'third_party') 'ffmpeg') (Join-Path 'bin' 'ffmpeg.exe')
# ---- GPU JPEG 2000 (nvJPEG2000) ----
Add-Type -TypeDefinition @"
public static class RawDiff {
  public static int MaxDiff(byte[] a, byte[] b, int skip) {
    int m = 0;
    for (int i = skip; i < a.Length && i < b.Length; i++) { if ((i - skip) % 4 == 3) continue; int d = a[i] - b[i]; if (d < 0) d = -d; if (d > m) m = d; }
    return m;
  }
  // Near black one code is a tiny amount of light, and a gamma 2.2 picture turns a minute change there into many codes.
  // A sample only counts when it is over the code limit; the result is the largest difference in linear light
  // (fraction of peak) among those samples, so bright areas are held to the code limit and dark ones to the light they emit.
  public static double LightOver(byte[] a, byte[] b, int skip, int codes) {
    double m = 0;
    for (int i = skip; i < a.Length && i < b.Length; i++) {
      if ((i - skip) % 4 == 3 || System.Math.Abs(a[i] - b[i]) <= codes) continue;
      double d = System.Math.Abs(System.Math.Pow(a[i] / 255.0, 2.2) - System.Math.Pow(b[i] / 255.0, 2.2));
      if (d > m) m = d;
    }
    return m;
  }
}
"@
$maxLight = 0.005   # 0.5 % of peak: what a sample over its code limit may differ by

Add-Type -TypeDefinition @"
using System; using System.IO;
public static class RawStat {
  // raw dump of the player: "WDPV", width, height (uint32 LE), then RGBA
  public static int W(byte[] d) { return BitConverter.ToInt32(d, 4); }
  public static int H(byte[] d) { return BitConverter.ToInt32(d, 8); }
  public static double MeanChannel(byte[] d, int ch) { long s = 0, n = 0; for (int i = 12 + ch; i < d.Length; i += 4 * 17) { s += d[i]; n++; } return (double)s / n; }
  public static int MaxChroma(byte[] d) { int m = 0; for (int i = 12; i + 2 < d.Length; i += 4 * 53) { int a = Math.Max(d[i], Math.Max(d[i+1], d[i+2])) - Math.Min(d[i], Math.Min(d[i+1], d[i+2])); if (a > m) m = a; } return m; }
  public static int TopBlackRows(byte[] d) { int w = W(d), h = H(d); for (int y = 0; y < h; y++) { for (int x = 0; x < w; x += 7) { int i = 12 + (y * w + x) * 4; if (d[i] > 8 || d[i+1] > 8 || d[i+2] > 8) return y; } } return h; }
  public static double MirrorDiff(byte[] a, byte[] b) { int w = W(a), h = H(a); double t = 0; long c = 0; for (int y = 0; y < h; y += 37) for (int x = 0; x < w; x += 31) { int i = 12 + (y * w + x) * 4, j = 12 + (y * w + (w - 1 - x)) * 4; t += Math.Abs(a[i] - b[j]) + Math.Abs(a[i+1] - b[j+1]); c += 2; } return t / c; }
  public static string Centre(byte[] d) { int w = W(d), h = H(d); int i = 12 + ((h / 2) * w + w / 2) * 4; return d[i] + "," + d[i+1] + "," + d[i+2]; }
  // peak (0..1) of one channel of a 24-bit PCM WAV written by the extract tool (68-byte header)
  public static double WavPeak(string path, int channels, int channel) {
    byte[] d = File.ReadAllBytes(path); int n = (d.Length - 68) / (3 * channels); int peak = 0;
    for (int i = 0; i < n; i += 7) { int o = 68 + (i * channels + channel) * 3; int v = d[o] | (d[o+1] << 8) | (d[o+2] << 16); if ((v & 0x800000) != 0) v |= unchecked((int)0xFF000000); v = Math.Abs(v); if (v > peak) peak = v; }
    return peak / 8388607.0;
  }
}
"@
$flatLog = Get-Content -Raw (Join-Path $Out 'flat2k24.log')
$hasGpuEnc = $flatLog -match 'JPEG 2000 encoder: GPU \(CUDA, nvJPEG2000'
$gpuDll = Test-Path (Join-Path (Split-Path $Exe) 'nvjpeg2k_0.dll')
$cpuLog = Get-Content -Raw (Join-Path $Out 'cpu2k24.log')
$okEncSwitch = ($cpuLog -match 'JPEG 2000 encoder: CPU')
$gpuDcp = Get-ChildItem -LiteralPath (Join-Path $Out 'flat2k24') -Directory | Select-Object -First 1
$cpuDcp = Get-ChildItem -LiteralPath (Join-Path $Out 'cpu2k24') -Directory | Select-Object -First 1
$null = Run-Exe @('--player-test', $gpuDcp.FullName, '30', '0', (Join-Path $Out 'a_gg.raw')) (Join-Path $Out 'gg.log')
$null = Run-Exe @('--player-test', $gpuDcp.FullName, '30', '0', (Join-Path $Out 'a_gc.raw'), 'cpu') (Join-Path $Out 'gc.log')
$null = Run-Exe @('--player-test', $cpuDcp.FullName, '30', '0', (Join-Path $Out 'a_cc.raw'), 'cpu') (Join-Path $Out 'cc.log')
$gg = [IO.File]::ReadAllBytes((Join-Path $Out 'a_gg.raw')); $gc = [IO.File]::ReadAllBytes((Join-Path $Out 'a_gc.raw')); $cc = [IO.File]::ReadAllBytes((Join-Path $Out 'a_cc.raw'))
$dDec = [RawDiff]::MaxDiff($gg, $gc, 12)     # GPU decoder vs CPU decoder, same GPU-encoded stream
$dEnc = [RawDiff]::MaxDiff($gc, $cc, 12)     # GPU-encoded vs CPU-encoded, both decoded with OpenJPEG
$lDec = [RawDiff]::LightOver($gg, $gc, 12, 6)
$lEnc = [RawDiff]::LightOver($gc, $cc, 12, 16)
$okGpu = $gpuDll -and $hasGpuEnc -and $okEncSwitch -and ((Get-Content -Raw (Join-Path $Out 'gg.log')) -match '\[GPU \(CUDA, nvJPEG2000\)\]') -and ($lDec -le $maxLight) -and ($lEnc -le $maxLight)
Write-Host ("[gpu-j2k] gpu-dll={0} gpu-encoder={1} cpu-switch={2} decoder-diff={3} ({4:P2} light over limit) encoder-diff={5} ({6:P2} light over limit)" -f $gpuDll, $hasGpuEnc, $okEncSwitch, $dDec, $lDec, $dEnc, $lEnc)
$results += [pscustomobject]@{ Case = 'gpu-j2k'; Convert = $okGpu; Validate = $true; Verify = $true }
Write-Host ("[gpu-j2k] {0}" -f $(if ($okGpu) {'PASS'} else {'FAIL'}))

# ---- NVDEC (GPU video decoding of the source): same picture as the software decoder ----
if (Test-Path $ffmpegPath) {
    $hd = Join-Path $Out 'hd264.mp4'
    & $ffmpegPath -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=2' -c:v libopenh264 -pix_fmt yuv420p $hd
    $null = Run-Exe @('--convert', $hd, (Join-Path $Out 'nv1'), 'Nv', '24', '2k', 'flat') (Join-Path $Out 'nv1.log')
    $null = Run-Exe @('--convert', $hd, (Join-Path $Out 'nv2'), 'Nv', '24', '2k', 'flat', '--cpu-decode') (Join-Path $Out 'nv2.log')
    $l1 = Get-Content -Raw (Join-Path $Out 'nv1.log'); $l2 = Get-Content -Raw (Join-Path $Out 'nv2.log')
    $d1 = Get-ChildItem -LiteralPath (Join-Path $Out 'nv1') -Directory | Select-Object -First 1
    $d2 = Get-ChildItem -LiteralPath (Join-Path $Out 'nv2') -Directory | Select-Object -First 1
    $null = Run-Exe @('--player-test', $d1.FullName, '20', '0', (Join-Path $Out 'n1.raw')) (Join-Path $Out 'n1.log')
    $null = Run-Exe @('--player-test', $d2.FullName, '20', '0', (Join-Path $Out 'n2.raw')) (Join-Path $Out 'n2.log')
    $n1 = [IO.File]::ReadAllBytes((Join-Path $Out 'n1.raw')); $n2 = [IO.File]::ReadAllBytes((Join-Path $Out 'n2.raw'))
    $nvDiff = [RawDiff]::MaxDiff($n1, $n2, 12)
    $nvLight = [RawDiff]::LightOver($n1, $n2, 12, 4)
    $okNv = ($l1 -match 'h264_cuvid \(GPU, NVDEC\)') -and ($l2 -notmatch 'cuvid') -and ($l1 -match 'RESULT: OK') -and ($l2 -match 'RESULT: OK') -and ($nvLight -le $maxLight)
    Write-Host ("[nvdec] max pixel difference vs software decoding: {0} ({1:P2} light over limit)" -f $nvDiff, $nvLight)
    $results += [pscustomobject]@{ Case = 'nvdec'; Convert = $okNv; Validate = $true; Verify = $true }
    Write-Host ("[nvdec] {0}" -f $(if ($okNv) {'PASS'} else {'FAIL'}))
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $Out 'nv1'), (Join-Path $Out 'nv2'), $hd -ErrorAction SilentlyContinue
}

# ---- Player: decode picture, read sound; encrypted DCP needs its key file; a short muted playback must keep up ----
$clearDcp = Get-ChildItem -LiteralPath (Join-Path $Out 'flat2k24') -Directory | Select-Object -First 1
$encDcp2 = Get-ChildItem -LiteralPath (Join-Path $Out 'enc2k24') -Directory | Select-Object -First 1
$raw = Join-Path $Out 'frame.raw'
$rc = Run-Exe @('--player-test', $clearDcp.FullName, '30', '0', $raw) (Join-Path $Out 'play1.log')
$t = Get-Content -Raw (Join-Path $Out 'play1.log')
$bytes = if (Test-Path $raw) { [IO.File]::ReadAllBytes($raw) } else { @() }
$okPlay = ($rc -eq 0) -and ($t -match 'decoded frame 30: 1998x1080, audio read') -and ($bytes.Length -gt 12) -and ($bytes.Length -eq 12 + 1998 * 1080 * 4)
$results += [pscustomobject]@{ Case = 'player-decode'; Convert = $okPlay; Validate = $true; Verify = $true }
Write-Host ("[player-decode] {0}" -f $(if ($okPlay) {'PASS'} else {'FAIL'}))

$rcE = Run-Exe @('--player-test', $encDcp2.FullName, '10', '1', $raw) (Join-Path $Out 'play2.log')
$keyFile = Get-ChildItem -LiteralPath (Join-Path $Out 'enc2k24') -Filter '*_KEYS.txt' | Select-Object -First 1
$hidden = "$($keyFile.FullName).hidden"
Move-Item -LiteralPath $keyFile.FullName -Destination $hidden
$rcNoKey = Run-Exe @('--player-test', $encDcp2.FullName, '10', '1', $raw) (Join-Path $Out 'play3.log')
Move-Item -LiteralPath $hidden -Destination $keyFile.FullName
$okEnc = ($rcE -eq 0) -and ($rcNoKey -ne 0) -and ((Get-Content -Raw (Join-Path $Out 'play3.log.err')) -match '_KEYS\.txt')
$results += [pscustomobject]@{ Case = 'player-encrypted'; Convert = $okEnc; Validate = $true; Verify = $true }
Write-Host ("[player-encrypted] {0}" -f $(if ($okEnc) {'PASS'} else {'FAIL'}))

$rcB = Run-Exe @('--player-bench', $clearDcp.FullName, '2', '1') (Join-Path $Out 'bench.log')
$bt = Get-Content -Raw (Join-Path $Out 'bench.log')
$okBench = ($rcB -eq 0) -and ($bt -match 'frame (\d+) \(([\d.]+) s of programme\)') -and ([double]$Matches[2] -ge 1.4)
$results += [pscustomobject]@{ Case = 'player-playback'; Convert = $okBench; Validate = $true; Verify = $true }
Write-Host ("[player-playback] {0}" -f $(if ($okBench) {'PASS'} else {'FAIL'}))

# ---- Image sequence and still image as sources ----
$ffmpeg = Join-Path $PSScriptRoot '..\third_party\ffmpeg\bin\ffmpeg.exe'
if (Test-Path $ffmpeg) {
    $imgDir = Join-Path $Out 'imgs'
    New-Item -ItemType Directory -Force -Path $imgDir | Out-Null
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=2' -start_number 1 (Join-Path $imgDir 'seq_%04d.png')
    & $ffmpeg -y -loglevel error -f lavfi -i 'color=c=blue:size=1280x720:d=1' -frames:v 1 (Join-Path $imgDir 'still.png')
    $rcS = Run-Exe @('--convert', (Join-Path $imgDir 'seq_0001.png'), (Join-Path $imgDir 'o1'), 'Seq', '24', '2k', 'flat') (Join-Path $Out 'seq.log')
    $okSeq = ($rcS -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'seq.log')) -match 'DCP written: 48 frames')
    $rcT = Run-Exe @('--convert', (Join-Path $imgDir 'still.png'), (Join-Path $imgDir 'o2'), 'Still', '24', '2k', 'flat', '0', '2') (Join-Path $Out 'still.log')
    $okStill = ($rcT -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'still.log')) -match 'DCP written: 48 frames')
    $results += [pscustomobject]@{ Case = 'image-sequence'; Convert = $okSeq; Validate = $true; Verify = $true }
    $results += [pscustomobject]@{ Case = 'still-image'; Convert = $okStill; Validate = $true; Verify = $true }
    Write-Host ("[image-sequence] {0}" -f $(if ($okSeq) {'PASS'} else {'FAIL'}))
    Write-Host ("[still-image] {0}" -f $(if ($okStill) {'PASS'} else {'FAIL'}))
    Remove-Item -Recurse -Force -LiteralPath $imgDir -ErrorAction SilentlyContinue
}


# ---- Tracks, 7.1, reel cut points, playlist and the integrated tools (OpenDCP-style) ----
if (Test-Path $ffmpeg) {
    $mt = Join-Path $Out 'mt'
    New-Item -ItemType Directory -Force -Path $mt | Out-Null
    [IO.File]::WriteAllText((Join-Path $mt 's.srt'), "1`r`n00:00:00,500 --> 00:00:02,000`r`nHello track`r`n`r`n2`r`n00:00:02,500 --> 00:00:03,500`r`nSecond cue`r`n", (New-Object Text.UTF8Encoding($false)))
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=4' -f lavfi -i 'sine=f=440:d=4' -f lavfi -i 'sine=f=880:d=4,aformat=channel_layouts=5.1' -i (Join-Path $mt 's.srt') -map 0:v -map 1:a -map 2:a -map 3 -c:v libopenh264 -pix_fmt yuv420p -c:a aac -c:s srt -metadata:s:a:0 language=eng -metadata:s:a:1 language=spa (Join-Path $mt 'multi.mkv')
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=3' -f lavfi -i 'sine=f=330:d=3,aformat=channel_layouts=7.1' -map 0:v -map 1:a -c:v libopenh264 -pix_fmt yuv420p -c:a pcm_s24le (Join-Path $mt 's71.mov')
    $multi = Join-Path $mt 'multi.mkv'; $s71 = Join-Path $mt 's71.mov'
    function Add-Result([string]$name, [bool]$ok) {
        $script:results += [pscustomobject]@{ Case = $name; Convert = $ok; Validate = $true; Verify = $true }
        Write-Host ("[{0}] {1}" -f $name, $(if ($ok) {'PASS'} else {'FAIL'}))
    }
    function First-Dcp([string]$dir) { $d = Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue | Select-Object -First 1; if ($d) { $d.FullName } else { '' } }

    # probe lists the tracks
    $null = Run-Exe @('--probe', $multi) (Join-Path $Out 'probe.log')
    $pt = Get-Content -Raw (Join-Path $Out 'probe.log')
    Add-Result 'probe-tracks' (($pt -match 'audio 1: aac, 1 ch') -and ($pt -match 'audio 2: aac, 6 ch') -and ($pt -match 'subtitle 3: subrip'))

    # second audio track + embedded subtitle track
    $dTr = Join-Path $Out 'tracks'
    $rc = Run-Exe @('--convert', $multi, $dTr, 'Tracks', '24', '2k', 'flat', '0', '0', '0', '--audio-track', '2', '--sub-track', '3', '--sub-font', $Font) (Join-Path $Out 'tracks.log')
    $dcp = First-Dcp $dTr
    $okTr = ($rc -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'tracks.log')) -match 'Subtitles: 2 cues') -and ($dcp -ne '')
    if ($dcp) { & $validator $dcp *> $null; $okTr = $okTr -and ($LASTEXITCODE -eq 0) }
    Add-Result 'audio-and-subtitle-track' $okTr
    Add-Libdcp 'audio-and-subtitle-track' $dcp
    Remove-Item -Recurse -Force -LiteralPath $dTr -ErrorAction SilentlyContinue

    # 7.1: rear surrounds on channels 11 and 12 of a 16-channel file (ISDCF)
    $d71 = Join-Path $Out 'c71'
    $rc = Run-Exe @('--convert', $s71, $d71, 'Sound71', '24', '2k', 'flat', '0', '0', '0', '--channels', '8') (Join-Path $Out 'c71.log')
    $dcp = First-Dcp $d71
    $ok71 = ($rc -eq 0) -and ($dcp -ne '')
    $snd = if ($dcp) { Get-ChildItem -LiteralPath $dcp -Filter 'SND_*.mxf' | Select-Object -First 1 } else { $null }
    if ($snd) {
        $null = Run-Exe @('--mxf-info', $snd.FullName) (Join-Path $Out 'info71.log')
        $ok71 = $ok71 -and ((Get-Content -Raw (Join-Path $Out 'info71.log')) -match 'sound 16 channels')
        & $validator $dcp *> $null
        $ok71 = $ok71 -and ($LASTEXITCODE -eq 0)
        $cplText = Get-Content -Raw (Get-ChildItem -LiteralPath $dcp -Filter 'CPL_*.xml' | Select-Object -First 1).FullName
        $ok71 = $ok71 -and ($cplText -match '71/L,R,C,LFE,Lss,Rss,-,-,-,-,Lrs,Rrs')
    } else { $ok71 = $false }
    Add-Result 'sound-7.1' $ok71
    Add-Libdcp 'sound-7.1' $dcp

    # channel positions: every channel of a 7.1 source has its own level; HI comes from an extra file
    $lv = 'aevalsrc=0.1*sin(2764*t)|0.2*sin(2764*t)|0.3*sin(2764*t)|0.4*sin(377*t)|0.5*sin(2764*t)|0.6*sin(2764*t)|0.7*sin(2764*t)|0.8*sin(2764*t):c=7.1:s=48000:d=3'
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=3' -f lavfi -i $lv -c:v libopenh264 -pix_fmt yuv420p -c:a pcm_s24le (Join-Path $mt 'lv.mkv')
    & $ffmpeg -y -loglevel error -f lavfi -i 'aevalsrc=0.9*sin(2764*t):s=48000:d=3' -c:a pcm_s24le (Join-Path $mt 'hi.wav')
    [IO.File]::WriteAllText((Join-Path $mt 'fr.srt'), "1`r`n00:00:00,500 --> 00:00:02,000`r`nBonjour`r`n", (New-Object Text.UTF8Encoding($false)))
    $dAc = Join-Path $Out 'access'
    $rc = Run-Exe @('--convert', (Join-Path $mt 'lv.mkv'), $dAc, 'Access', '24', '2k', 'flat', '0', '0', '0', (Join-Path $mt 's.srt'), '--channels', '8', '--stem', ('6|' + (Join-Path $mt 'hi.wav')), '--sub-extra', ('fr|' + (Join-Path $mt 'fr.srt'))) (Join-Path $Out 'access.log')
    $main = Join-Path $dAc 'Access_2K_FLAT_24fps'; $vf = Join-Path $dAc 'Access_FR_VF'
    $okPos = ($rc -eq 0) -and (Test-Path $main)
    if ($okPos) {
        $wavA = Join-Path $Out 'access.wav'
        $null = Run-Exe @('--extract', (Get-ChildItem -LiteralPath $main -Filter 'SND_*.mxf').FullName, $wavA) (Join-Path $Out 'accessx.log')
        $want = 0.1, 0.2, 0.3, 0.4, 0.7, 0.8, 0.9, 0, 0, 0, 0.5, 0.6, 0, 0, 0, 0
        for ($c = 0; $c -lt 16; $c++) { if ([Math]::Abs([RawStat]::WavPeak($wavA, 16, $c) - $want[$c]) -gt 0.02) { $okPos = $false } }
        $okPos = $okPos -and ((Get-Content -Raw (Get-ChildItem -LiteralPath $main -Filter 'CPL_*.xml').FullName) -match '71/L,R,C,LFE,Lss,Rss,HI,-,-,-,Lrs,Rrs')
    }
    Add-Result 'sound-7.1-channel-positions-and-HI' $okPos
    Add-Libdcp 'sound-7.1-channel-positions-and-HI' $main
    $okVf = (Test-Path $vf) -and ((Get-ChildItem -LiteralPath $vf -Filter 'SUB_*.mxf').Count -eq 1) -and ((Get-ChildItem -LiteralPath $vf -Filter 'PIC_*.mxf').Count -eq 0)
    if ($okVf -and $haveLibdcp) {
        $bad = @(& $DcpVerifier -q $vf $main 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -match '^Error:' })
        $okVf = $bad.Count -eq 0
    }
    Add-Result 'subtitle-language-version-file' $okVf
    Remove-Item -Recurse -Force -LiteralPath $dAc -ErrorAction SilentlyContinue

    # Dolby Digital (AC-3) export keeps the six channels of the DCP
    $ac3 = Join-Path $Out 'ac3.mp4'
    $rcA = Run-Exe @('--export-mp4', $dcp, $ac3, '640', '--ac3') (Join-Path $Out 'ac3.log')
    $ffprobe = Join-Path (Split-Path $ffmpegPath) 'ffprobe.exe'
    $infoA = if (Test-Path $ac3) { (& $ffprobe -v error -select_streams a:0 -show_entries stream=codec_name,channels -of csv=p=0 $ac3) -join '' } else { '' }
    Add-Result 'export-mp4-ac3' (($rcA -eq 0) -and ($infoA -match 'ac3,6'))

    # tools: sound MXF -> WAV (8 channels), picture MXF -> J2K files, J2K + WAV -> DCP, MXF -> DCP
    if ($snd) {
        $pic = Get-ChildItem -LiteralPath $dcp -Filter 'PIC_*.mxf' | Select-Object -First 1
        $wav = Join-Path $Out 'x.wav'; $j2k = Join-Path $Out 'xj2k'
        $rcW = Run-Exe @('--extract', $snd.FullName, $wav) (Join-Path $Out 'xw.log')
        $rcJ = Run-Exe @('--extract', $pic.FullName, $j2k) (Join-Path $Out 'xj.log')
        $okW = ($rcW -eq 0) -and (Test-Path $wav) -and ((Get-Item $wav).Length -eq (68 + 72 * 2000 * 16 * 3))
        Add-Result 'tool-extract-sound' $okW
        $okJ = ($rcJ -eq 0) -and ((Get-ChildItem -LiteralPath $j2k -Filter '*.j2c').Count -eq 72)
        Add-Result 'tool-extract-picture' $okJ
        $dF = Join-Path $Out 'fromj2k'
        $rcF = Run-Exe @('--from-j2k', $j2k, $wav, $dF, 'FromJ2k', '24') (Join-Path $Out 'fj.log')
        $dcpF = First-Dcp $dF
        $okF = ($rcF -eq 0) -and ($dcpF -ne '') -and ((Run-Exe @('--verify', $dcpF) (Join-Path $Out 'fjv.log')) -eq 0)
        Add-Result 'tool-j2k-and-wav-to-dcp' $okF
        Add-Libdcp 'tool-j2k-and-wav-to-dcp' $dcpF
        $dA = Join-Path $Out 'asm'
        $rcA = Run-Exe @('--assemble', $dA, 'Asm', $pic.FullName, $snd.FullName) (Join-Path $Out 'asm.log')
        $dcpA = First-Dcp $dA
        $okA = ($rcA -eq 0) -and ($dcpA -ne '') -and ((Run-Exe @('--verify', $dcpA) (Join-Path $Out 'asmv.log')) -eq 0)
        Add-Result 'tool-assemble-dcp' $okA
        Add-Libdcp 'tool-assemble-dcp' $dcpA
        Remove-Item -Recurse -Force -LiteralPath $j2k, $dF, $dA, $wav -ErrorAction SilentlyContinue
    }
    Remove-Item -Recurse -Force -LiteralPath $d71 -ErrorAction SilentlyContinue

    # tools: subtitles to DCP (SMPTE MXF with font, then read back)
    $dS = Join-Path $Out 'subconv'
    $rcS = Run-Exe @('--sub-convert', (Join-Path $mt 's.srt'), $dS, '24', '--font', $Font, '--title', 'SubTest') (Join-Path $Out 'subc.log')
    $okS = ($rcS -eq 0) -and (Test-Path (Join-Path $dS 'SubTest.mxf'))
    if ($okS) {
        $null = Run-Exe @('--mxf-info', (Join-Path $dS 'SubTest.mxf')) (Join-Path $Out 'subi.log')
        $rcX = Run-Exe @('--extract', (Join-Path $dS 'SubTest.mxf'), (Join-Path $dS 'x')) (Join-Path $Out 'subx.log')
        $okS = ((Get-Content -Raw (Join-Path $Out 'subi.log')) -match 'subtitles') -and ($rcX -eq 0) -and (Test-Path (Join-Path $dS 'x\font_1.ttf'))
    }
    Add-Result 'tool-subtitles-to-dcp' $okS
    Remove-Item -Recurse -Force -LiteralPath $dS -ErrorAction SilentlyContinue

    # reels at cut points: 1 s and 2.5 s -> three reels
    $dR = Join-Path $Out 'rcuts'
    $rc = Run-Exe @('--convert', $multi, $dR, 'Cuts', '24', '2k', 'flat', '0', '0', '0', '--reel-at', '1,2.5') (Join-Path $Out 'rcuts.log')
    $dcp = First-Dcp $dR
    $okR = ($rc -eq 0) -and ($dcp -ne '') -and ((Get-ChildItem -LiteralPath $dcp -Filter 'PIC_*.mxf').Count -eq 3) -and ((Get-Content -Raw (Join-Path $Out 'rcuts.log')) -match 'RESULT: OK')
    Add-Result 'reels-at-cut-points' $okR
    Add-Libdcp 'reels-at-cut-points' $dcp
    Remove-Item -Recurse -Force -LiteralPath $dR -ErrorAction SilentlyContinue

    # playlist: two clips, one reel each
    $dP = Join-Path $Out 'plist'
    $rc = Run-Exe @('--convert', $multi, $dP, 'Playlist', '24', '2k', 'flat', '0', '0', '0', '--clip', $s71, '--reel-at-clips') (Join-Path $Out 'plist.log')
    $dcp = First-Dcp $dP
    $okP = ($rc -eq 0) -and ($dcp -ne '') -and ((Get-ChildItem -LiteralPath $dcp -Filter 'PIC_*.mxf').Count -eq 2) -and ((Get-Content -Raw (Join-Path $Out 'plist.log')) -match 'CPL_\w+\.xml: 2 reel\(s\), 169 frames')
    Add-Result 'playlist-two-clips' $okP
    Add-Libdcp 'playlist-two-clips' $dcp
    Remove-Item -Recurse -Force -LiteralPath $dP -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force -LiteralPath $mt -ErrorAction SilentlyContinue
}


# ---- Picture (scale, colour, LUT, filters), upmix, DCP to DCP, version file, 3D and resuming ----
if (Test-Path $ffmpeg) {
    $pt = Join-Path $Out 'pt'
    New-Item -ItemType Directory -Force -Path $pt | Out-Null
    function Add-Result2([string]$name, [bool]$ok) {
        $script:results += [pscustomobject]@{ Case = $name; Convert = $ok; Validate = $true; Verify = $true }
        Write-Host ("[{0}] {1}" -f $name, $(if ($ok) {'PASS'} else {'FAIL'}))
    }
    function Dcp-First([string]$dir) { $d = Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue | Select-Object -First 1; if ($d) { $d.FullName } else { '' } }
    function Frame-Raw([string[]]$opts, [string]$name, [string]$src) {
        $o = Join-Path $pt $name
        $null = Run-Exe (@('--convert', $src, $o, 'P', '24', '2k', 'flat', '0', '0', '0') + $opts) (Join-Path $Out "$name.log")
        $d = Dcp-First $o
        if (-not $d) { return $null }
        $null = Run-Exe @('--player-test', $d, '20', '0', (Join-Path $pt "$name.raw")) (Join-Path $Out "$name.p.log")
        Remove-Item -Recurse -Force -LiteralPath $o -ErrorAction SilentlyContinue
        if (Test-Path (Join-Path $pt "$name.raw")) { return [IO.File]::ReadAllBytes((Join-Path $pt "$name.raw")) } else { return $null }
    }
    $src = Join-Path $pt 'v.mp4'
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=2' -c:v libopenh264 -pix_fmt yuv420p $src
    $base = Frame-Raw @() 'base' $src
    $grade = Frame-Raw @('--grade', '0,1,0,1') 'grade' $src
    Add-Result2 'picture-grade-desaturate' (($base -ne $null) -and ($grade -ne $null) -and ([RawStat]::MaxChroma($base) -gt 100) -and ([RawStat]::MaxChroma($grade) -le 4))
    $flip = Frame-Raw @('--filter', 'hflip') 'flip' $src
    Add-Result2 'picture-filter-hflip' (($flip -ne $null) -and ([RawStat]::MirrorDiff($flip, $base) -lt 2.0) -and ([RawStat]::MirrorDiff($base, $base) -gt 20.0))
    $zoom = Frame-Raw @('--scale', 'zoom:50') 'zoom' $src
    Add-Result2 'picture-scale-zoom' (($zoom -ne $null) -and ([RawStat]::TopBlackRows($zoom) -ge 200) -and ([RawStat]::TopBlackRows($base) -le 2))
    $lin = Frame-Raw @('--in-gamma', 'linear') 'lin' $src
    Add-Result2 'picture-source-gamma' (($lin -ne $null) -and ([RawStat]::MeanChannel($lin, 1) -gt [RawStat]::MeanChannel($base, 1) + 10))
    $gam = Frame-Raw @('--gamut', '2020') 'gam' $src
    Add-Result2 'picture-source-gamut' (($gam -ne $null) -and ([RawStat]::MeanChannel($gam, 1) -lt [RawStat]::MeanChannel($base, 1) - 2))
    # invert LUT
    $n = 5; $cube = @('LUT_3D_SIZE 5')
    for ($b = 0; $b -lt $n; $b++) { for ($g = 0; $g -lt $n; $g++) { for ($r = 0; $r -lt $n; $r++) { $cube += [string]::Format([Globalization.CultureInfo]::InvariantCulture, '{0:F6} {1:F6} {2:F6}', (1 - $r / ($n - 1)), (1 - $g / ($n - 1)), (1 - $b / ($n - 1))) } } }
    $cubeFile = Join-Path $pt 'inv.cube'
    [IO.File]::WriteAllLines($cubeFile, $cube)
    $lut = Frame-Raw @('--lut', $cubeFile) 'lut' $src
    Add-Result2 'picture-3d-lut' (($lut -ne $null) -and ([Math]::Abs([RawStat]::MeanChannel($lut, 0) + [RawStat]::MeanChannel($base, 0) - 255) -lt 20))
    $rcBad = Run-Exe @('--convert', $src, (Join-Path $pt 'bad'), 'P', '24', '2k', 'flat', '0', '0', '0', '--filter', 'nosuchfilter=1') (Join-Path $Out 'badfilter.log')
    Add-Result2 'picture-invalid-filter-fails' (($rcBad -ne 0) -and ((Get-Content -Raw (Join-Path $Out 'badfilter.log')) -match 'invalid video filter'))
    $rcOk = Run-Exe @('--convert', $src, (Join-Path $pt 'ok'), 'P', '24', '2k', 'flat', '0', '0', '0', '--filter', 'yadif=mode=0,atadenoise,unsharp=luma_msize_x=5:luma_msize_y=5:luma_amount=0.8') (Join-Path $Out 'okfilter.log')
    Add-Result2 'picture-filter-chain' (($rcOk -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'okfilter.log')) -match 'RESULT: OK'))
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'ok'), (Join-Path $pt 'bad') -ErrorAction SilentlyContinue

    # repeat a clip N times; own colour for a clip (the programme's colour stays for the rest)
    $rcR1 = Run-Exe @('--convert', $src, (Join-Path $pt 'rp1'), 'R', '24', '2k', 'flat', '0', '0', '0') (Join-Path $Out 'rp1.log')
    $rcR3 = Run-Exe @('--convert', $src, (Join-Path $pt 'rp3'), 'R', '24', '2k', 'flat', '0', '0', '0', '--repeat', '3') (Join-Path $Out 'rp3.log')
    $d1r = Dcp-First (Join-Path $pt 'rp1'); $d3r = Dcp-First (Join-Path $pt 'rp3')
    $okRep = ($d1r -ne '') -and ($d3r -ne '')
    if ($okRep) {
        $null = Run-Exe @('--verify', $d1r) (Join-Path $Out 'rp1v.log'); $null = Run-Exe @('--verify', $d3r) (Join-Path $Out 'rp3v.log')
        $f1 = [regex]::Match((Get-Content -Raw (Join-Path $Out 'rp1v.log')), '(\d+) frames').Groups[1].Value
        $f3 = [regex]::Match((Get-Content -Raw (Join-Path $Out 'rp3v.log')), '(\d+) frames').Groups[1].Value
        $okRep = ($f1 -ne '') -and ([int]$f3 -eq 3 * [int]$f1)
    }
    Add-Result2 'repeat-clip-n-times' $okRep
    Add-Libdcp 'repeat-clip-n-times' $d3r
    $clipLook = Frame-Raw @('--clip-look', '0:grade=0,1,0,1') 'cl' $src
    Add-Result2 'per-clip-colour' (($clipLook -ne $null) -and ([RawStat]::MaxChroma($clipLook) -le 4) -and ([RawStat]::MaxChroma($base) -gt 100))
    $rcL2 = Run-Exe @('--convert', $src, (Join-Path $pt 'cl2'), 'R', '24', '2k', 'flat', '0', '0', '0', '--clip', $src, '--clip-look', '1:grade=0,1,0,1') (Join-Path $Out 'cl2.log')
    $dcl2 = Dcp-First (Join-Path $pt 'cl2')
    $okCl2 = ($rcL2 -eq 0) -and ($dcl2 -ne '')
    if ($okCl2) {
        $null = Run-Exe @('--player-test', $dcl2, '10', '0', (Join-Path $pt 'cl2a.raw')) (Join-Path $Out 'cl2a.log')
        $null = Run-Exe @('--player-test', $dcl2, "$([int]$f1 + 22)", '0', (Join-Path $pt 'cl2b.raw')) (Join-Path $Out 'cl2b.log')
        $ra = [IO.File]::ReadAllBytes((Join-Path $pt 'cl2a.raw')); $rb = [IO.File]::ReadAllBytes((Join-Path $pt 'cl2b.raw'))
        $okCl2 = ([RawStat]::MaxChroma($ra) -gt 100) -and ([RawStat]::MaxChroma($rb) -le 4)
    }
    Add-Result2 'per-clip-colour-second-clip-only' $okCl2
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'rp1'), (Join-Path $pt 'rp3'), (Join-Path $pt 'cl2') -ErrorAction SilentlyContinue

    # the live monitor (programme mode) shows the same picture as the DCP the settings produce (frame 20)
    $mon = Frame-Raw @('--filter', 'hflip', '--grade', '0.05,1.1,0.6,1') 'mon' $src
    $liveRaw = Join-Path $pt 'live.raw'
    $rcLv = Run-Exe @('--live-test', $src, ([string](20 / 24.0)).Replace(',', '.'), $liveRaw, '0,0,0,0', '0.05,1.1,0.6,1', 'hflip') (Join-Path $Out 'live.log')
    $okLive = ($mon -ne $null) -and ($rcLv -eq 0) -and (Test-Path $liveRaw)
    if ($okLive) { $lv = [IO.File]::ReadAllBytes($liveRaw); $okLive = ($lv.Length -eq $mon.Length) }
    if ($okLive) { foreach ($c in 0, 1, 2) { if ([Math]::Abs([RawStat]::MeanChannel($lv, $c) - [RawStat]::MeanChannel($mon, $c)) -gt 3) { $okLive = $false } } }
    Add-Result2 'monitor-live-picture-matches-dcp' $okLive

    # video scopes and "go to timecode" (parsing + the scope of that frame)
    $dsc = Dcp-First (Join-Path $pt 'rp3')
    $scSrcDcp = Join-Path $pt 'scdcp'
    $null = Run-Exe @('--convert', $src, $scSrcDcp, 'S', '24', '2k', 'flat', '0', '0', '0') (Join-Path $Out 'scdcp.log')
    $dsc = Dcp-First $scSrcDcp
    $okSc = $dsc -ne ''
    if ($okSc) {
        foreach ($case in @(@('00:00:01:05', 29), @('1.5s', 36), @('0:12', 12), @('17', 17))) {
            $null = Run-Exe @('--scope-test', $dsc, $case[0], '0', (Join-Path $pt 'sc.raw')) (Join-Path $Out 'sc.log')
            $okSc = $okSc -and ((Get-Content -Raw (Join-Path $Out 'sc.log')) -match "frame $($case[1]) ")
        }
        $dims = @(@(0, 512, 256), @(1, 512, 256), @(2, 256, 256))
        foreach ($dm in $dims) {
            $null = Run-Exe @('--scope-test', $dsc, '10', "$($dm[0])", (Join-Path $pt 'sc.raw')) (Join-Path $Out 'sc.log')
            $raw = [IO.File]::ReadAllBytes((Join-Path $pt 'sc.raw'))
            $okSc = $okSc -and ([RawStat]::W($raw) -eq $dm[1]) -and ([RawStat]::H($raw) -eq $dm[2]) -and ([RawStat]::MaxChroma($raw) -gt 40)
        }
        $rcBadTc = Run-Exe @('--scope-test', $dsc, 'abc', '0', (Join-Path $pt 'sc.raw')) (Join-Path $Out 'sc_bad.log')
        $okSc = $okSc -and ($rcBadTc -ne 0)
    }
    Add-Result2 'video-scope-and-goto-timecode' $okSc
    Remove-Item -Recurse -Force -LiteralPath $scSrcDcp -ErrorAction SilentlyContinue

    # upmix: stereo with different channels -> centre, LFE and surrounds carry sound
    $stereo = Join-Path $pt 'st.mov'
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=640x360:rate=24:duration=2' -f lavfi -i 'aevalsrc=0.5*sin(2*PI*440*t)|0.5*sin(2*PI*660*t):s=48000:d=2' -c:v libopenh264 -pix_fmt yuv420p -c:a pcm_s24le $stereo
    foreach ($mode in @('um', 'um0')) {
        $o = Join-Path $pt $mode
        $x = if ($mode -eq 'um') { @('--upmix') } else { @() }
        $null = Run-Exe (@('--convert', $stereo, $o, 'U', '24', '2k', 'flat', '0', '0', '0') + $x) (Join-Path $Out "$mode.log")
        $d = Dcp-First $o
        $sndf = Get-ChildItem -LiteralPath $d -Filter 'SND_*.mxf' | Select-Object -First 1
        $null = Run-Exe @('--extract', $sndf.FullName, (Join-Path $pt "$mode.wav")) (Join-Path $Out "$mode.x.log")
        Remove-Item -Recurse -Force -LiteralPath $o -ErrorAction SilentlyContinue
    }
    $upC = [RawStat]::WavPeak((Join-Path $pt 'um.wav'), 8, 2); $upLs = [RawStat]::WavPeak((Join-Path $pt 'um.wav'), 8, 4); $upL = [RawStat]::WavPeak((Join-Path $pt 'um.wav'), 8, 0)
    $noC = [RawStat]::WavPeak((Join-Path $pt 'um0.wav'), 8, 2)
    Add-Result2 'sound-upmix' (($upC -gt 0.05) -and ($upLs -gt 0.02) -and ($upL -gt 0.2) -and ($noC -lt 0.001))

    # waveform
    $null = Run-Exe @('--waveform', $stereo) (Join-Path $Out 'wave.log')
    Add-Result2 'waveform' ((Get-Content -Raw (Join-Path $Out 'wave.log')) -match 'waveform: 100 buckets, [12]\.\d+ s, peak 0\.[3-6]\d*, (9\d|100) buckets with sound')

    # DCP to DCP: the codestreams stay bit-identical; Interop <-> SMPTE; encrypted round trip
    $sub = Join-Path $pt 's.srt'
    [IO.File]::WriteAllText($sub, "1`r`n00:00:00,500 --> 00:00:01,500`r`nHi`r`n", (New-Object Text.UTF8Encoding($false)))
    $null = Run-Exe @('--convert', $src, (Join-Path $pt 'o1'), 'Src', '24', '2k', 'flat', '0', '0', '1', $sub) (Join-Path $Out 'src1.log')
    $d1 = Dcp-First (Join-Path $pt 'o1')
    $null = Run-Exe @('--rewrap', $d1, (Join-Path $pt 'o2'), 'ToInterop', '--standard', 'interop') (Join-Path $Out 'rw1.log')
    $d2 = Dcp-First (Join-Path $pt 'o2')
    $null = Run-Exe @('--rewrap', $d1, (Join-Path $pt 'o3'), 'Enc', '--encrypt') (Join-Path $Out 'rw2.log')
    $d3 = Dcp-First (Join-Path $pt 'o3')
    $key3 = Get-ChildItem -LiteralPath (Join-Path $pt 'o3') -Filter '*_KEYS.txt' | Select-Object -First 1
    $null = Run-Exe @('--rewrap', $d3, (Join-Path $pt 'o4'), 'Back', '--key-file', $key3.FullName) (Join-Path $Out 'rw3.log')
    $d4 = Dcp-First (Join-Path $pt 'o4')
    function Pic-Hashes([string]$dcp, [string]$tag) {
        $pic = Get-ChildItem -LiteralPath $dcp -Filter 'PIC_1_*.mxf' | Select-Object -First 1
        $dir = Join-Path $pt "x_$tag"
        $null = Run-Exe @('--extract', $pic.FullName, $dir) (Join-Path $Out "x_$tag.log")
        $h = (Get-ChildItem -LiteralPath $dir -Filter '*.j2c' | Sort-Object Name | ForEach-Object { (Get-FileHash -Algorithm SHA1 $_.FullName).Hash }) -join ','
        return $h
    }
    $h1 = Pic-Hashes $d1 'a'; $h2 = Pic-Hashes $d2 'b'
    $same = ($h1 -ne '') -and ($h1 -eq $h2)
    $okRw = $same -and ((Run-Exe @('--verify', $d2) (Join-Path $Out 'rwv1.log')) -eq 0) -and ((Run-Exe @('--verify', $d3) (Join-Path $Out 'rwv2.log')) -eq 0) -and ((Run-Exe @('--verify', $d4) (Join-Path $Out 'rwv3.log')) -eq 0)
    Add-Result2 'dcp-to-dcp-rewrap' $okRw
    Add-Libdcp 'dcp-to-dcp-interop' $d2
    Add-Libdcp 'dcp-to-dcp-encrypted' $d3
    Add-Libdcp 'dcp-to-dcp-decrypted' $d4

    # version file: a new subtitle MXF on top of the original; picture and sound are only referenced
    $sub2 = Join-Path $pt 's2.srt'
    [IO.File]::WriteAllText($sub2, "1`r`n00:00:00,200 --> 00:00:00,900`r`nNew version`r`n", (New-Object Text.UTF8Encoding($false)))
    $null = Run-Exe @('--sub-convert', $sub2, (Join-Path $pt 'vsub'), '24', '--title', 'NewSub') (Join-Path $Out 'vsub.log')
    $null = Run-Exe @('--version-file', $d1, (Join-Path $pt 'vf'), 'VF', '--sub', (Join-Path $pt 'vsub\NewSub.mxf')) (Join-Path $Out 'vf.log')
    $dvf = Dcp-First (Join-Path $pt 'vf')
    $okVf = ($dvf -ne '') -and ((Get-ChildItem -LiteralPath $dvf -Filter 'PIC_*.mxf').Count -eq 0) -and ((Get-ChildItem -LiteralPath $dvf -Filter 'SUB_*.mxf').Count -ge 1)
    if ($okVf) {
        $pk = Get-Content -Raw (Get-ChildItem -LiteralPath $dvf -Filter 'PKL_*.xml' | Select-Object -First 1).FullName
        $okVf = ($pk -notmatch 'PIC_') -and ($pk -match 'application/mxf')
        if ($haveLibdcp) {
            # the verifier needs the original next to the version file: merge both packages in one folder with one ASSETMAP
            $mg = Join-Path $pt 'merged'
            Copy-Item -Recurse -LiteralPath $d1 -Destination $mg
            Get-ChildItem -LiteralPath $dvf -File | Where-Object { $_.Name -notmatch '^(ASSETMAP|VOLINDEX)' } | Copy-Item -Destination $mg
            [xml]$am1 = Get-Content -Raw (Join-Path $mg 'ASSETMAP.xml')
            [xml]$am2 = Get-Content -Raw (Join-Path $dvf 'ASSETMAP.xml')
            foreach ($a in @($am2.AssetMap.AssetList.Asset)) { [void]$am1.AssetMap.AssetList.AppendChild($am1.ImportNode($a, $true)) }
            $am1.Save((Join-Path $mg 'ASSETMAP.xml'))
            $l = & $DcpVerifier -q $mg 2>&1 | ForEach-Object { "$_" }
            $badVf = @($l | Where-Object { $_ -match '^Error:' })
            if ($badVf.Count) { Write-Host ("    libdcp: " + $badVf[0]) }
            $okVf = $okVf -and ($badVf.Count -eq 0)
            Remove-Item -Recurse -Force -LiteralPath $mg -ErrorAction SilentlyContinue
        }
    }
    Add-Result2 'dcp-version-file' $okVf
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'o1'), (Join-Path $pt 'o2'), (Join-Path $pt 'o3'), (Join-Path $pt 'o4'), (Join-Path $pt 'vf'), (Join-Path $pt 'vsub'), (Join-Path $pt 'x_a'), (Join-Path $pt 'x_b') -ErrorAction SilentlyContinue

    # closed captions (own track) and subtitles moved between Interop and SMPTE
    $capSrt = Join-Path $pt 'cc.srt'
    [IO.File]::WriteAllText($capSrt, "1`r`n00:00:00,400 --> 00:00:01,500`r`n[door slams]`r`nWho is there?`r`n", (New-Object Text.UTF8Encoding($false)))
    foreach ($std in @('smpte', 'interop')) {
        $o = Join-Path $pt "cc_$std"
        $x = if ($std -eq 'interop') { @('--interop') } else { @() }
        $rcC = Run-Exe (@('--convert', $src, $o, 'CC', '24', '2k', 'flat', '0', '0', '0', $sub, '--cc', $capSrt, '--cc-lang', 'en') + $x) (Join-Path $Out "cc_$std.log")
        $dcc = Dcp-First $o
        $okCc = ($rcC -eq 0) -and ($dcc -ne '') -and ((Get-Content -Raw (Join-Path $Out "cc_$std.log")) -match 'Closed captions: 1 cues') -and ((Get-ChildItem -LiteralPath $dcc -Filter 'CC_*').Count -eq 1)
        $cplT = if ($dcc) { Get-Content -Raw (Get-ChildItem -LiteralPath $dcc -Filter 'CPL_*.xml' | Select-Object -First 1).FullName } else { '' }
        $okCc = $okCc -and $(if ($std -eq 'smpte') { $cplT -match 'ClosedCaption xmlns:tt="http://www.smpte-ra.org/schemas/429-12/2008/TT"' } else { $cplT -match 'MainClosedCaption xmlns:cc=' })
        Add-Result2 "closed-captions-$std" $okCc
        Add-Libdcp "closed-captions-$std" $dcc
        if ($std -eq 'smpte') {
            $null = Run-Exe @('--rewrap', $dcc, (Join-Path $pt 'cc_to_io'), 'ToInterop', '--standard', 'interop') (Join-Path $Out 'cc_rw1.log')
            $dio = Dcp-First (Join-Path $pt 'cc_to_io')
            $okRw1 = ($dio -ne '') -and ((Get-ChildItem -LiteralPath $dio -Filter 'SUB_*.xml').Count -eq 1) -and ((Get-ChildItem -LiteralPath $dio -Filter 'CC_*.xml').Count -eq 1)
            if ($okRw1) { $okRw1 = ((Get-Content -Raw (Get-ChildItem -LiteralPath $dio -Filter 'SUB_*.xml' | Select-Object -First 1).FullName) -match 'TimeIn="00:00:00:125"') -and ((Get-Content -Raw (Get-ChildItem -LiteralPath $dio -Filter 'CC_*.xml' | Select-Object -First 1).FullName) -match 'door slams') }
            Add-Result2 'subtitles-smpte-to-interop' $okRw1
            Add-Libdcp 'subtitles-smpte-to-interop' $dio
        } else {
            $null = Run-Exe @('--rewrap', $dcc, (Join-Path $pt 'cc_to_smpte'), 'ToSmpte', '--standard', 'smpte', '--encrypt') (Join-Path $Out 'cc_rw2.log')
            $dsm = Dcp-First (Join-Path $pt 'cc_to_smpte')
            $okRw2 = ($dsm -ne '') -and ((Get-ChildItem -LiteralPath $dsm -Filter 'SUB_*.mxf').Count -eq 1) -and ((Get-ChildItem -LiteralPath $dsm -Filter 'CC_*.mxf').Count -eq 1) -and ((Run-Exe @('--verify', $dsm) (Join-Path $Out 'cc_rwv.log')) -eq 0)
            Add-Result2 'subtitles-interop-to-smpte-encrypted' $okRw2
            Add-Libdcp 'subtitles-interop-to-smpte-encrypted' $dsm
        }
    }
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'cc_smpte'), (Join-Path $pt 'cc_interop'), (Join-Path $pt 'cc_to_io'), (Join-Path $pt 'cc_to_smpte') -ErrorAction SilentlyContinue

    # stereoscopic 3D from a side-by-side clip (left half red, right half blue)
    $sbs = Join-Path $pt 'sbs.mp4'
    & $ffmpeg -y -loglevel error -f lavfi -i 'color=c=red:size=960x1080:rate=24:duration=2' -f lavfi -i 'color=c=blue:size=960x1080:rate=24:duration=2' -filter_complex '[0][1]hstack' -c:v libopenh264 -pix_fmt yuv420p $sbs
    $null = Run-Exe @('--convert', $sbs, (Join-Path $pt 'd3'), 'D3', '24', '2k', 'flat', '0', '0', '0', '--3d', 'sbs') (Join-Path $Out 'd3.log')
    $dd3 = Dcp-First (Join-Path $pt 'd3')
    $ok3d = ($dd3 -ne '') -and ((Get-Content -Raw (Join-Path $Out 'd3.log')) -match 'RESULT: OK')
    if ($ok3d) {
        $pic3 = Get-ChildItem -LiteralPath $dd3 -Filter 'PIC_*.mxf' | Select-Object -First 1
        $null = Run-Exe @('--mxf-info', $pic3.FullName) (Join-Path $Out 'd3i.log')
        $null = Run-Exe @('--extract', $pic3.FullName, (Join-Path $pt 'd3x')) (Join-Path $Out 'd3x.log')
        $null = Run-Exe @('--player-test', $dd3, '10', '0', (Join-Path $pt 'd3.raw')) (Join-Path $Out 'd3p.log')
        $ok3d = ((Get-Content -Raw (Join-Path $Out 'd3i.log')) -match 'stereoscopic 3D') -and ((Get-ChildItem -LiteralPath (Join-Path $pt 'd3x') -Filter '*.j2c').Count -eq 96) -and ([RawStat]::Centre([IO.File]::ReadAllBytes((Join-Path $pt 'd3.raw'))) -match '^25[0-5],\d+,\d$')
    }
    Add-Result2 'stereoscopic-3d' $ok3d
    Add-Libdcp 'stereoscopic-3d' $dd3
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'd3'), (Join-Path $pt 'd3x') -ErrorAction SilentlyContinue

    # fades, bit-rate limit, burned subtitles, stems, 3D from two files, combining, verified copy, MP4 export, metadata
    $fx = Join-Path $pt 'fx.mp4'
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=3' -f lavfi -i 'sine=f=440:d=3' -c:v libopenh264 -pix_fmt yuv420p -c:a aac $fx
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'fd'), 'Fd', '24', '2k', 'flat', '0', '0', '0', '--fade-in', '1', '--fade-out', '1') (Join-Path $Out 'fd.log')
    $dfd = Dcp-First (Join-Path $pt 'fd')
    $okFd = $dfd -ne ''
    if ($okFd) {
        foreach ($fr in 0, 36, 70) { $null = Run-Exe @('--player-test', $dfd, "$fr", '0', (Join-Path $pt "fd$fr.raw")) (Join-Path $Out "fd$fr.log") }
        $l0 = [RawStat]::MeanChannel([IO.File]::ReadAllBytes((Join-Path $pt 'fd0.raw')), 1); $l1 = [RawStat]::MeanChannel([IO.File]::ReadAllBytes((Join-Path $pt 'fd36.raw')), 1); $l2 = [RawStat]::MeanChannel([IO.File]::ReadAllBytes((Join-Path $pt 'fd70.raw')), 1)
        $okFd = ($l0 -lt $l1 * 0.3) -and ($l2 -lt $l1 * 0.5)
        $sndFd = Get-ChildItem -LiteralPath $dfd -Filter 'SND_*.mxf' | Select-Object -First 1
        $null = Run-Exe @('--extract', $sndFd.FullName, (Join-Path $pt 'fd.wav')) (Join-Path $Out 'fdx.log')
        $okFd = $okFd -and ([RawStat]::WavPeak((Join-Path $pt 'fd.wav'), 8, 2) -gt 0.05)
    }
    Add-Result2 'fades-picture-and-sound' $okFd
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'fd') -ErrorAction SilentlyContinue

    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'br'), 'Br', '24', '2k', 'flat', '0', '0', '0', '--video-bit-rate', '100') (Join-Path $Out 'br.log')
    $okBr = ((Get-Content -Raw (Join-Path $Out 'br.log')) -match 'peak (\d+\.\d) Mbit/s') -and ([double]$Matches[1] -le 100.5) -and ((Get-Content -Raw (Join-Path $Out 'br.log')) -match 'RESULT: OK')
    Add-Result2 'video-bit-rate-limit' $okBr
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'br') -ErrorAction SilentlyContinue

    $burnSrt = Join-Path $pt 'burn.srt'
    [IO.File]::WriteAllText($burnSrt, "1`r`n00:00:00,200 --> 00:00:02,800`r`nGRABADO`r`n", (New-Object Text.UTF8Encoding($false)))
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'bn'), 'Bn', '24', '2k', 'flat', '0', '0', '0', $burnSrt, '--burn-subtitles') (Join-Path $Out 'bn.log')
    $dbn = Dcp-First (Join-Path $pt 'bn')
    $okBn = ($dbn -ne '') -and ((Get-ChildItem -LiteralPath $dbn -Filter 'SUB_*').Count -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'bn.log')) -match 'RESULT: OK')
    Add-Result2 'subtitles-burned-in' $okBn
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'bn') -ErrorAction SilentlyContinue

    $stA = Join-Path $pt 'sa.wav'; $stB = Join-Path $pt 'sb.wav'
    & $ffmpeg -y -loglevel error -f lavfi -i 'sine=f=440:d=3' -ac 1 -c:a pcm_s24le $stA
    & $ffmpeg -y -loglevel error -f lavfi -i 'sine=f=880:d=3' -ac 1 -c:a pcm_s24le $stB
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'sm'), 'Sm', '24', '2k', 'flat', '0', '0', '0', '--map', '-1,-1,-1,-1,-1,-1', '--stem', "0|$stA|-6", '--stem', "4|$stB") (Join-Path $Out 'sm.log')
    $dsm = Dcp-First (Join-Path $pt 'sm')
    $okSm = $dsm -ne ''
    if ($okSm) {
        $sndSm = Get-ChildItem -LiteralPath $dsm -Filter 'SND_*.mxf' | Select-Object -First 1
        $null = Run-Exe @('--extract', $sndSm.FullName, (Join-Path $pt 'sm.wav')) (Join-Path $Out 'smx.log')
        $p0 = [RawStat]::WavPeak((Join-Path $pt 'sm.wav'), 8, 0); $p2 = [RawStat]::WavPeak((Join-Path $pt 'sm.wav'), 8, 2); $p4 = [RawStat]::WavPeak((Join-Path $pt 'sm.wav'), 8, 4)
        $okSm = ($p0 -gt 0.05 -and $p0 -lt 0.08) -and ($p2 -lt 0.001) -and ($p4 -gt 0.1)
    }
    Add-Result2 'audio-stems-to-channels' $okSm
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'sm') -ErrorAction SilentlyContinue

    $eyeL = Join-Path $pt 'eL.mp4'; $eyeR = Join-Path $pt 'eR.mp4'
    & $ffmpeg -y -loglevel error -f lavfi -i 'color=c=red:size=1280x720:rate=24:duration=2' -c:v libopenh264 -pix_fmt yuv420p $eyeL
    & $ffmpeg -y -loglevel error -f lavfi -i 'color=c=blue:size=1280x720:rate=24:duration=2' -c:v libopenh264 -pix_fmt yuv420p $eyeR
    $null = Run-Exe @('--convert', $eyeL, (Join-Path $pt 'e3'), 'E3', '24', '2k', 'flat', '0', '0', '0', '--right-eye', $eyeR) (Join-Path $Out 'e3.log')
    $de3 = Dcp-First (Join-Path $pt 'e3')
    $ok3 = ($de3 -ne '') -and ((Get-Content -Raw (Join-Path $Out 'e3.log')) -match 'RESULT: OK')
    if ($ok3) {
        $pic3b = Get-ChildItem -LiteralPath $de3 -Filter 'PIC_*.mxf' | Select-Object -First 1
        $null = Run-Exe @('--extract', $pic3b.FullName, (Join-Path $pt 'e3x')) (Join-Path $Out 'e3x.log')
        $lf = (Get-Item (Join-Path $pt 'e3x\frame_000001_L.j2c')).Length; $rf = (Get-Item (Join-Path $pt 'e3x\frame_000001_R.j2c')).Length
        $null = Run-Exe @('--player-test', $de3, '10', '0', (Join-Path $pt 'e3.raw')) (Join-Path $Out 'e3p.log')
        $ok3 = ((Get-ChildItem -LiteralPath (Join-Path $pt 'e3x') -Filter '*.j2c').Count -eq 96) -and ($lf -ne $rf) -and ([RawStat]::Centre([IO.File]::ReadAllBytes((Join-Path $pt 'e3.raw'))) -match '^25[0-5],\d+,\d$')
    }
    Add-Result2 'stereoscopic-3d-two-files' $ok3
    Add-Libdcp 'stereoscopic-3d-two-files' $de3
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'e3'), (Join-Path $pt 'e3x') -ErrorAction SilentlyContinue

    # combine two DCPs, verified copy (and a damaged source must fail), export to MP4
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'k1'), 'K1', '24', '2k', 'flat', '0', '1', '0') (Join-Path $Out 'k1.log')
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'k2'), 'K2', '24', '2k', 'flat', '1', '3', '0') (Join-Path $Out 'k2.log')
    $dk1 = Dcp-First (Join-Path $pt 'k1'); $dk2 = Dcp-First (Join-Path $pt 'k2')
    $null = Run-Exe @('--combine', (Join-Path $pt 'kc'), 'Comb', $dk1, $dk2) (Join-Path $Out 'kc.log')
    $dkc = Dcp-First (Join-Path $pt 'kc')
    $okKc = ($dkc -ne '') -and ((Run-Exe @('--verify', $dkc) (Join-Path $Out 'kcv.log')) -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'kcv.log')) -match '2 reel\(s\), 72 frames')
    Add-Result2 'combine-dcps' $okKc
    Add-Libdcp 'combine-dcps' $dkc
    $rcCp = Run-Exe @('--copy-dcp', $dk1, (Join-Path $pt 'cp')) (Join-Path $Out 'cp.log')
    $okCp = ($rcCp -eq 0) -and ((Get-Content -Raw (Join-Path $Out 'cp.log')) -match 'Copied and verified: 3 assets')
    # damage the source after the PKL was written: the copy must not verify
    $pk = Get-ChildItem -LiteralPath $dk1 -Filter 'PIC_*.mxf' | Select-Object -First 1
    $fsx = [IO.File]::Open($pk.FullName, 'Open', 'ReadWrite'); $fsx.Seek(100000, 'Begin') | Out-Null; $fsx.WriteByte(0x77); $fsx.Close()
    $rcBad = Run-Exe @('--copy-dcp', $dk1, (Join-Path $pt 'cp2')) (Join-Path $Out 'cp2.log')
    Add-Result2 'copy-dcp-verified' ($okCp -and ($rcBad -ne 0) -and ((Get-Content -Raw "$(Join-Path $Out 'cp2.log').err") -match 'does not match'))
    $mp4 = Join-Path $pt 'ex.mp4'
    $rcEx = Run-Exe @('--export-mp4', $dkc, $mp4, '640') (Join-Path $Out 'ex.log')
    Add-Result2 'export-dcp-to-mp4' (($rcEx -eq 0) -and (Test-Path $mp4) -and ((Get-Item $mp4).Length -gt 20000))
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'k1'), (Join-Path $pt 'k2'), (Join-Path $pt 'kc'), (Join-Path $pt 'cp'), (Join-Path $pt 'cp2') -ErrorAction SilentlyContinue

    # full metadata: written to the CPL and accepted by libdcp
    $null = Run-Exe @('--convert', $fx, (Join-Path $pt 'md'), 'Mi Pelicula Larga', '24', '2k', 'flat', '0', '0', '0', $sub, '--sub-lang', 'es', '--isdcf', '--full-title', 'Mi Película: el regreso', '--audio-lang', 'es', '--territory', 'ES', '--version-number', '3', '--version-status', 'temp', '--chain', 'CineChain', '--distributor', 'DistX', '--facility', 'LAB', '--studio', 'EST', '--luminance', '48,fl', '--add-rating', 'http://www.mpaa.org/2003-ratings|PG-13', '--add-rating', 'http://example.org/ratings|12A', '--alt-version', 'Version Dub', '--red-band') (Join-Path $Out 'md.log')
    $dmd = Dcp-First (Join-Path $pt 'md')
    $okMd = $dmd -ne ''
    if ($okMd) {
        $cplMd = Get-Content -Raw (Get-ChildItem -LiteralPath $dmd -Filter 'CPL_*.xml' | Select-Object -First 1).FullName
        $okMd = ($cplMd -match '<meta:ReleaseTerritory>ES<') -and ($cplMd -match '<meta:VersionNumber status="temp">3<') -and ($cplMd -match '<meta:Chain>CineChain<') -and ($cplMd -match 'meta:Luminance units="foot-lambert">48') -and ($cplMd -match 'meta:AlternateContentVersionList') -and ($cplMd -match '<Label>12A</Label>') -and ($cplMd -match '<Language>es</Language>') -and ((Split-Path $dmd -Leaf) -match '^MiPeliculaLarg_FTR-3-Temp-RedBand-CineChai-48fl_F-178_ES-ES_ES-PG13_51_2K_EST_\d{8}_LAB_SMPTE_OV$')
    }
    Add-Result2 'metadata-and-isdcf-name' $okMd
    Add-Libdcp 'metadata-and-isdcf-name' $dmd
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'md') -ErrorAction SilentlyContinue

    # resuming: the first run fails after 150 frames (reels of 2 s), the second continues from the finished reels
    $longClip = Join-Path $pt 'lg.mp4'
    & $ffmpeg -y -loglevel error -f lavfi -i 'testsrc2=size=1280x720:rate=24:duration=10' -c:v libopenh264 -pix_fmt yuv420p $longClip
    Remove-Item -Recurse -Force -LiteralPath (Join-Path $pt 'rs') -ErrorAction SilentlyContinue
    $env:WINDCP_TEST_FAIL_AT = '150'
    $rc1 = Run-Exe @('--convert', $longClip, (Join-Path $pt 'rs'), 'Res', '24', '2k', 'flat', '0', '0', '2') (Join-Path $Out 'rs1.log')
    Remove-Item Env:\WINDCP_TEST_FAIL_AT
    $rc2 = Run-Exe @('--convert', $longClip, (Join-Path $pt 'rs'), 'Res', '24', '2k', 'flat', '0', '0', '2') (Join-Path $Out 'rs2.log')
    $l2 = Get-Content -Raw (Join-Path $Out 'rs2.log')
    $drs = Dcp-First (Join-Path $pt 'rs')
    $okRs = ($rc1 -ne 0) -and ($rc2 -eq 0) -and ($l2 -match 'Resuming an interrupted run: 3 reel\(s\), 144 frames') -and ($l2 -match 'RESULT: OK') -and ($drs -ne '') -and (-not (Test-Path (Join-Path $drs '_windcp_resume.txt')))
    if ($okRs) { $okRs = ((Get-Content -Raw (Get-ChildItem -LiteralPath $drs -Filter 'CPL_*.xml' | Select-Object -First 1).FullName) -match '<IntrinsicDuration>48</IntrinsicDuration>') }
    Add-Result2 'resume-after-failure' $okRs
    Add-Libdcp 'resume-after-failure' $drs
    Remove-Item -Recurse -Force -LiteralPath $pt -ErrorAction SilentlyContinue
}

# ---- Negative tests: a corrupted package, and a CPL edited after signing, must FAIL verification ----
$tcpl = Get-ChildItem -LiteralPath $encDcp.FullName -Filter 'CPL_*.xml' | Select-Object -First 1
[IO.File]::WriteAllText($tcpl.FullName, ([IO.File]::ReadAllText($tcpl.FullName) -replace '<AnnotationText>', '<AnnotationText>edited '), (New-Object Text.UTF8Encoding($false)))
$negSig = ((Run-Exe @('--verify', $encDcp.FullName) (Join-Path $Out 'negsig.log')) -ne 0)
$results += [pscustomobject]@{ Case = 'verify-detects-edited-signed-cpl'; Convert = $negSig; Validate = $true; Verify = $true }
Write-Host ("[verify-detects-edited-signed-cpl] {0}" -f $(if ($negSig) {'PASS'} else {'FAIL'}))

# ---- Negative test: a corrupted package must FAIL verification ----
$victim = Get-ChildItem -LiteralPath (Join-Path $Out 'flat2k24') -Directory | Select-Object -First 1
$pic = Get-ChildItem -LiteralPath $victim.FullName -Filter 'PIC_*.mxf' | Select-Object -First 1
$fs = [IO.File]::Open($pic.FullName, 'Open', 'ReadWrite'); $fs.Seek(200000, 'Begin') | Out-Null; $fs.WriteByte(0x55); $fs.Close()
$neg = ((Run-Exe @('--verify', $victim.FullName) (Join-Path $Out 'neg.log')) -ne 0)
$results += [pscustomobject]@{ Case = 'verify-detects-corruption'; Convert = $neg; Validate = $true; Verify = $true }
Write-Host ("[verify-detects-corruption] {0}" -f $(if ($neg) {'PASS'} else {'FAIL'}))

$failed = @($results | Where-Object { -not ($_.Convert -and $_.Validate -and $_.Verify) })
Write-Host ''
Write-Host ("Result: {0} of {1} cases passed" -f ($results.Count - $failed.Count), $results.Count)
if ($failed.Count -gt 0) { $failed | ForEach-Object { Write-Host ("  FAILED: " + $_.Case) }; exit 1 } else { exit 0 }
