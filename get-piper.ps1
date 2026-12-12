<#
CoachNowPlaying - download Piper (offline voice for the announcements) and voices into ETS2. No admin rights needed.

  powershell -ExecutionPolicy Bypass -File get-piper.ps1            Piper + the German and British English voice
  powershell -ExecutionPolicy Bypass -File get-piper.ps1 fr_FR pl   ... plus the French and Polish voice (xx or xx_YY)
  powershell -ExecutionPolicy Bypass -File get-piper.ps1 all        ... plus every voice (33 more, about 2 GB)
  powershell -ExecutionPolicy Bypass -File get-piper.ps1 -List      show the voices that can be added
  ... get-piper.ps1 -GameDir "D:\SteamLibrary\steamapps\common\Euro Truck Simulator 2"   if it isn't found by itself

Nothing is bundled with this fork: the files come from upstream's releases (videtess/CoachNowPlaying) and each download
is checked against the sha256 below. Downloads are kept in %LOCALAPPDATA%\CoachNowPlaying\piper-cache.
Same as linux/get-piper.sh; keep the two in step.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$GameDir = "",
    [switch]$List,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Languages = @()
)
$ErrorActionPreference = 'Stop'

$Upstream = 'https://github.com/videtess/CoachNowPlaying/releases/download'
# Piper itself (piper.exe, onnxruntime, eSpeak NG data, de_DE + en_GB voice) is in the plugin ZIP.
$BaseZip = 'v0.9.0/CoachNowPlaying_v0.9.0.zip'
$BaseSha256 = '970e89c66543e22c1226db1e5d55a3a41a1dbb24ce85c3e8d5a354d7169c38c7'
# Voices for the other languages: one ZIP each, attached to upstream 0.8.0.
$VoiceTag = 'v0.8.0'
$Voices = [ordered]@{
    'bg_BG' = 'd91e874e970410520265773ac3c18e55d43a93901d280641e08b827b1498874d'
    'ca_ES' = '5616feefe6947d142a752c3c1578ed7547115cec34a297b983b5a2a66a424b35'
    'cs_CZ' = '6947c77a2c8850144c47396da52dc5e43de53fb1e95603f029e0646ceaffa7b9'
    'da_DK' = 'ffbfc96134ae175dd3e02f2b108a67f7f9525dc69cb9d2d5952f80ac65c46681'
    'el_GR' = '2cbf5ff3c22a4c4e0ac4b8fee6f58b33c97e33c6e724529e187f827ae506fa24'
    'en_US' = '9a248d5130a7fbe0603105018f908b3e9b193b8481d52c6dca83dbb8c73e8dbd'
    'es_ES' = '71684d527bc5985b8151b01dabe6debbbdeae1aad6fab5d52c3d3110c418095d'
    'es_MX' = '276d169fe55ae142eb878017f2c4cdc53ab9ab6c8b522d824847e7d1dd9ec262'
    'et_EE' = 'd6212e39721d2e85f3b1908a0c680b7ba82a3e144cfddc8afb5246c2b1a95e9a'
    'eu_ES' = '097f4d4f83b01631409a7f178827af8ba31e4641e83811939eaced6e680f7513'
    'fi_FI' = 'fbd5114699c88fc78f11163b0e3c45f90ffa9ea814019eb003d4c4cac0eea2cf'
    'fr_FR' = '166a849be01a4eb2d4bd54c0cff5a868d17ecf641c122e049833af5d8b733e40'
    'hu_HU' = '694cd9cddf27a1f993c0c42834acd2bbbada47237fa950cf8b3a77487f54f238'
    'it_IT' = '13057445dd926eccf3d9df0161fc4c44c3fe9d07c1eb6086b73792310d14ac99'
    'ka_GE' = 'ebaca52298bdbb86d0b3cfc00f87db45b98ec99a5dad99273ad94198dff0dade'
    'ko_KR' = 'e5ea5a524846a526118fa732f3af2af099a5b9755473a62f61fd6a9db855a947'
    'lv_LV' = 'c88efe44bd515b09b6d5a467a6e76b9af5586d6095895f86f641696d1f622396'
    'nl_BE' = '0a789ded062cf3dc3ce2513d27ec5143313f6d9f50325d2d67117bde75188307'
    'nl_NL' = '4a16eae2c1e4ed9733f8514d757d1eabc17063c3bfcf1dff1c2289d9bfc413b2'
    'no_NO' = '5baba87eedc7e304daa6ad4ea153ec895291e24743ef613d61c54dba99972fd5'
    'pl_PL' = '6266c0db6ffd6f5a83a9e594bbc7834e7a0ffab1f3eae6e6d45f9ff4c89589dc'
    'pt_BR' = '43956f4d921051ccfa26038a49ced8e231608f35fe76a3f45808c2b03c3f88df'
    'pt_PT' = '8883dd401a414b147c6afb209826ffb67f30d1dbd469cf18cc12784577b72132'
    'ro_RO' = '4cf07b751d728e51656b049bd4e9601c8070c064ed9d3f65d7beb1767118f9b2'
    'ru_RU' = '984d6b315996c9aeae554ae67116bd9ae56c85583230c790497c221323dc3579'
    'sk_SK' = 'dc494569b42f61274b9d18ec5672fac5d4bb0180235e7df5b050747fa3b40b1a'
    'sl_SI' = 'd7e47f62161063446bb11b407486fc7741f371b5800c7467248c16cff502fd77'
    'sr_RS' = 'b03c1a4f9b08a7f20fa64319315d6fc3abe4712b8e6f8d623b39c999ad99675c'
    'sv_SE' = '29e988a9904a80eda59dd210b1daa7f334a39408cca088a96e99a3455af22a61'
    'tr_TR' = 'f9385a20dd3f04e3264151f2804f27de559896a39e56f813bc8e1287c1df273b'
    'uk_UA' = '4fcf64b3f0f2c9c6fa913c0d3ceb0f6ef1161e5d52da1f07ce0e2545a74d51a6'
    'vi_VN' = 'bf6c292a4b84bc4a1deba025917ec3ecb39f21e07c83dc56ca3d0c4617321c88'
    'zh_CN' = 'c642f533e89ac7bd702ee0da1afc802672d30bee3c66b71eac027bc3bd04db0e'
}

if ($List) {
    Write-Host 'Included with Piper: de_DE en_GB'
    Write-Host ('Can be added: ' + ($Voices.Keys -join ' '))
    exit 0
}

# Language code -> voice code from the table: fr / fr-fr / FR_fr -> fr_FR; a bare code prefers xx_XX (nl -> nl_NL).
function Resolve-Voice([string]$Code) {
    $parts = $Code.Replace('-', '_').Split('_')
    $base = $parts[0].ToLowerInvariant()
    $region = if ($parts.Count -gt 1) { $parts[1].ToUpperInvariant() } else { $base.ToUpperInvariant() }
    if ($Voices.Contains("${base}_$region")) { return "${base}_$region" }
    if ($parts.Count -eq 1) { foreach ($k in $Voices.Keys) { if ($k.StartsWith("${base}_")) { return $k } } }
    return $null
}

$codes = @()
foreach ($w in $Languages) {
    if ($w -ieq 'all') { $codes = @($Voices.Keys); break }
    if (@('de', 'de_de', 'de-de', 'en', 'en_gb', 'en-gb') -contains $w.ToLowerInvariant()) { continue }  # come with Piper
    $r = Resolve-Voice $w
    if (-not $r) { Write-Error "No voice for '$w'. Run with -List to see the voices." -ErrorAction Continue; exit 2 }
    $codes += $r
}

# The game: Steam's own folder and every library in libraryfolders.vdf.
function Find-GameDir {
    $libs = @()
    try { $libs += (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name SteamPath).SteamPath } catch { }
    if (${env:ProgramFiles(x86)}) { $libs += Join-Path ${env:ProgramFiles(x86)} 'Steam' }
    foreach ($s in @($libs)) {
        $vdf = Join-Path $s 'steamapps\libraryfolders.vdf'
        if ($s -and (Test-Path -LiteralPath $vdf)) {
            foreach ($m in [regex]::Matches((Get-Content -Raw -LiteralPath $vdf), '"path"\s+"([^"]+)"')) {
                $libs += $m.Groups[1].Value.Replace('\\', '\')
            }
        }
    }
    foreach ($l in $libs) {
        if (-not $l) { continue }
        $g = Join-Path $l 'steamapps\common\Euro Truck Simulator 2'
        if (Test-Path -LiteralPath (Join-Path $g 'bin')) { return $g }
    }
    return $null
}
if (-not $GameDir) { $GameDir = Find-GameDir }
if (-not $GameDir -or -not (Test-Path -LiteralPath (Join-Path $GameDir 'bin'))) {
    Write-Error 'ETS2 not found - pass -GameDir "<path to Euro Truck Simulator 2>"' -ErrorAction Continue; exit 1
}
$Plugins = [IO.Path]::GetFullPath((Join-Path $GameDir 'bin\win_x64\plugins'))
[void][IO.Directory]::CreateDirectory($Plugins)

$Cache = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'CoachNowPlaying\piper-cache'
[void][IO.Directory]::CreateDirectory($Cache)

# Windows PowerShell 5.1 may not offer TLS 1.2 by itself (GitHub needs it).
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

function Get-Sha256([string]$Path) { (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant() }

# Download (or reuse) one file and check its sha256; a mismatch is deleted and stops the script.
function Get-Checked([string]$Url, [string]$Sha256) {
    $f = Join-Path $Cache ($Url.Split('/')[-1])
    if ((Test-Path -LiteralPath $f) -and (Get-Sha256 $f) -eq $Sha256) { return $f }
    Write-Host "    downloading $($Url.Split('/')[-1])"
    $part = "$f.part"
    $curl = Get-Command curl.exe -ErrorAction SilentlyContinue   # in Windows 10 1803 and newer; shows progress
    if ($curl) {
        & $curl.Source -fL --retry 3 --progress-bar -o $part $Url
        if ($LASTEXITCODE -ne 0) { throw "download failed: $Url" }
    } else {
        $ProgressPreference = 'SilentlyContinue'   # the progress bar makes Invoke-WebRequest very slow on 5.1
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $part
    }
    if ((Get-Sha256 $part) -ne $Sha256) {
        Remove-Item -LiteralPath $part -Force
        throw "sha256 mismatch for $($Url.Split('/')[-1]) - not installed"
    }
    Move-Item -LiteralPath $part -Destination $f -Force
    return $f
}

# Only CoachNowPlaying_piper\ is taken from the ZIPs (not the DLL or anything else in them).
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
function Expand-Piper([string]$Zip) {
    $z = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($e in $z.Entries) {
            $name = $e.FullName.Replace('\', '/')   # older upstream ZIPs were written with backslashes
            if (-not $name.StartsWith('CoachNowPlaying_piper/') -or $name.EndsWith('/')) { continue }
            $dest = [IO.Path]::GetFullPath((Join-Path $Plugins $name))
            if (-not $dest.StartsWith($Plugins + [IO.Path]::DirectorySeparatorChar)) { throw "unsafe path in ZIP: $name" }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $dest, $true)
        }
    } finally { $z.Dispose() }
}

Write-Host "==> Piper (upstream $BaseZip)"
Expand-Piper (Get-Checked "$Upstream/$BaseZip" $BaseSha256)
foreach ($c in $codes) {
    Write-Host "==> voice $c"
    Expand-Piper (Get-Checked "$Upstream/$VoiceTag/CoachNowPlaying_voice_$c.zip" $Voices[$c])
}

$piper = Join-Path $Plugins 'CoachNowPlaying_piper'
$have = Get-ChildItem -LiteralPath (Join-Path $piper 'voice') -Filter *.onnx | ForEach-Object { $_.Name.Split('-')[0] } | Sort-Object -Unique
Write-Host "==> $piper"
Write-Host "    voices: $($have -join ' ')"
Write-Host '    Restart the game if it is running. Pick the language in CoachNowPlaying.ini, [announce] language=.'
