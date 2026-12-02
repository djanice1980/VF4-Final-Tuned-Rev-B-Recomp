# collect_windows_test.ps1: runs the Windows game through a list of test cases and gathers everything a
# report needs into one zip file: what the PC is (Windows, graphics chips and their drivers, screens and
# their modes, the settings Windows has for games), what the game's folder holds, and for every case its
# settings, its log, how it ended and its pictures.
#
# How to run it (Windows 10 or 11; nothing to install):
#   1. Put this file anywhere on the PC that has the game.
#   2. Open PowerShell (Start menu, type "powershell", Enter) and run, with the game's own folder:
#        powershell -ExecutionPolicy Bypass -File "C:\path\to\collect_windows_test.ps1" -Game "C:\path\to\the game's folder"
#      (-ExecutionPolicy Bypass holds for this one run only: Windows does not run script files otherwise.)
#   3. Leave the PC alone while it runs: the game's window opens once per case and closes by itself.
#      A case takes a minute and a half; the script says which one runs.
#   4. It ends by naming the zip file it wrote, beside this script: vf4ft-test-DATE-TIME.zip.
#
# Options:
#   -Game DIR     the game's folder: the one with vf4ft.exe, or the launcher's with game\vf4ft.exe in it
#                 (default: this script's folder)
#   -Cases FILE   other cases than the built-in ones, one a line:  name|seconds|options|settings
#                 (seconds: the longest the case may take; options: the game's command line options;
#                 settings: lines of settings.txt with "+" between them). Lines starting with # are skipped.
#   -Only NAMES   only the cases with these names (commas between)
#   -NoRun        nothing is run: only what the PC is and what the game's folder holds
#   -Out DIR      where the zip goes (default: this script's folder)
#
# The tests use folders of their own for the game's settings and saves: the player's own are only read
# (copied into the zip), never changed. The game runs without sound. Nothing is sent anywhere: the zip
# is the player's to hand on. The PC's name and the Windows user's name are taken out of every text
# file in it ("PC-NAME", "USER").
param(
    [string]$Game = "",
    [string]$Cases = "",
    [string]$Only = "",
    [switch]$NoRun,
    [string]$Out = ""
)
$ErrorActionPreference = "Continue"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Game) { $Game = $here }
if (-not $Out) { $Out = $here }

# --- the cases: the attract sequence to vertical blank 4400, pictures at 3700 and 4300 ---
$shots = "--clock fixed --shot 3700 a.bmp --shot 4300 d.bmp"
$builtin = @(
    "vulkan|240|$shots|graphics = vulkan",
    "directx|240|$shots|graphics = directx",
    "vulkan-ssao|240|$shots|graphics = vulkan+occlusion = ssao",
    "directx-ssao|240|$shots|graphics = directx+occlusion = ssao",
    "vulkan-rt|300|$shots|graphics = vulkan+raytracing = on+rayquality = medium",
    "directx-rt|300|$shots|graphics = directx+raytracing = on+rayquality = medium",
    "vulkan-wide|240|$shots|graphics = vulkan+picture = 16:9",
    "vulkan-dlss|240|$shots|graphics = vulkan+upscaler = dlss-quality",
    "vulkan-fsr|240|$shots|graphics = vulkan+upscaler = fsr-quality",
    "software|240|$shots|renderer = software"
)
$frames = 4400

function Say($t) { Write-Host $t }

# --- the game ---
$exe = $null
foreach ($c in @((Join-Path $Game "vf4ft.exe"), (Join-Path $Game "game\vf4ft.exe"))) {
    if (Test-Path -LiteralPath $c) { $exe = (Resolve-Path -LiteralPath $c).Path; break }
}
if (-not $exe) {
    Say "No vf4ft.exe in $Game or in its folder 'game'. Name the game's folder with -Game."
    Say "(The game is built by its launcher: if the launcher has not built it yet, start the launcher first.)"
    exit 1
}
$gameDir = Split-Path -Parent $exe
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$work = Join-Path $env:TEMP "vf4ft-test-$stamp"
New-Item -ItemType Directory -Force -Path $work | Out-Null
$sys = Join-Path $work "system"
New-Item -ItemType Directory -Force -Path $sys | Out-Null
Say "The game: $exe"
Say "Working in $work"

function Save($name, $block) {
    $f = Join-Path $sys $name
    try { & $block 2>&1 | Out-File -FilePath $f -Encoding utf8 -Width 400 }
    catch { "failed: $($_.Exception.Message)" | Out-File -FilePath $f -Encoding utf8 }
}

# --- what the PC is ---
Say "Gathering what the PC is ..."
Save "windows.txt" {
    $os = Get-CimInstance Win32_OperatingSystem
    $cv = Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion"
    "Windows: $($os.Caption) $($cv.DisplayVersion), version $($os.Version), build $($cv.CurrentBuild).$($cv.UBR), $($os.OSArchitecture)"
    "PowerShell: $($PSVersionTable.PSVersion)"
    $cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
    "Processor: $($cpu.Name.Trim()); $($cpu.NumberOfCores) cores, $($cpu.NumberOfLogicalProcessors) threads"
    "Memory: $([math]::Round($os.TotalVisibleMemorySize / 1MB, 1)) GB, $([math]::Round($os.FreePhysicalMemory / 1MB, 1)) GB free"
    $cs = Get-CimInstance Win32_ComputerSystem
    "Model: $($cs.Manufacturer) $($cs.Model)"
    $pw = Get-CimInstance -Namespace root\cimv2\power -ClassName Win32_PowerPlan -ErrorAction SilentlyContinue | Where-Object { $_.IsActive }
    if ($pw) { "Power plan: $($pw.ElementName)" }
    $bat = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($bat) { "Battery: status $($bat.BatteryStatus) (2 = on mains), $($bat.EstimatedChargeRemaining)%" }
}
Save "graphics.txt" {
    "== graphics chips (Win32_VideoController)"
    Get-CimInstance Win32_VideoController | ForEach-Object {
        ""
        "Name: $($_.Name)"
        "Driver: $($_.DriverVersion), dated $($_.DriverDate)"
        "Ids: $(($_.PNPDeviceID -split '\\')[1])"
        "Mode now: $($_.CurrentHorizontalResolution) x $($_.CurrentVerticalResolution) at $($_.CurrentRefreshRate) Hz, $($_.CurrentBitsPerPixel) bits"
        "Status: $($_.Status); memory field: $($_.AdapterRAM)"
    }
    ""
    "== screens (System.Windows.Forms)"
    Add-Type -AssemblyName System.Windows.Forms
    [System.Windows.Forms.Screen]::AllScreens | ForEach-Object {
        "$($_.DeviceName): $($_.Bounds.Width) x $($_.Bounds.Height) at $($_.Bounds.X),$($_.Bounds.Y); primary: $($_.Primary)"
    }
    ""
    "== screens' sizes and kinds (WmiMonitorBasicDisplayParams; no serial numbers)"
    Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBasicDisplayParams -ErrorAction SilentlyContinue | ForEach-Object {
        "active: $($_.Active); $($_.MaxHorizontalImageSize) x $($_.MaxVerticalImageSize) cm; input kind: $($_.VideoInputType)"
    }
    Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorConnectionParams -ErrorAction SilentlyContinue | ForEach-Object {
        "connection: $($_.VideoOutputTechnology) (5 HDMI, 10 or 11 DisplayPort, 2147483648 a laptop's own panel)"
    }
}
Save "windows-game-settings.txt" {
    "== HKCU\Software\Microsoft\DirectX\UserGpuPreferences (variable refresh, optimizations for windowed games, per-program GPU)"
    $p = Get-ItemProperty "HKCU:\Software\Microsoft\DirectX\UserGpuPreferences" -ErrorAction SilentlyContinue
    if ($p) { $p.PSObject.Properties | Where-Object { $_.Name -notlike "PS*" } | ForEach-Object { "$($_.Name) = $($_.Value)" } } else { "(none)" }
    ""
    "== hardware-accelerated GPU scheduling (HwSchMode: 2 on, 1 off)"
    $g = Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Control\GraphicsDrivers" -ErrorAction SilentlyContinue
    "HwSchMode = $($g.HwSchMode)"
    ""
    "== Game Mode and Game Bar"
    $gb = Get-ItemProperty "HKCU:\Software\Microsoft\GameBar" -ErrorAction SilentlyContinue
    "AutoGameModeEnabled = $($gb.AutoGameModeEnabled); AllowAutoGameMode = $($gb.AllowAutoGameMode)"
    $gd = Get-ItemProperty "HKCU:\System\GameConfigStore" -ErrorAction SilentlyContinue
    "GameDVR_Enabled = $($gd.GameDVR_Enabled); GameDVR_FSEBehaviorMode = $($gd.GameDVR_FSEBehaviorMode)"
    ""
    "== compatibility settings Windows holds for the game's programs"
    foreach ($k in @("HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers", "HKLM:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers")) {
        $l = Get-ItemProperty $k -ErrorAction SilentlyContinue
        if ($l) { $l.PSObject.Properties | Where-Object { $_.Name -like "*vf4ft*" } | ForEach-Object { "$($_.Name) = $($_.Value)" } }
    }
    ""
    "== Vulkan layers that load into every program (overlays, recorders)"
    foreach ($k in @("HKLM:\SOFTWARE\Khronos\Vulkan\ImplicitLayers", "HKCU:\SOFTWARE\Khronos\Vulkan\ImplicitLayers", "HKLM:\SOFTWARE\WOW6432Node\Khronos\Vulkan\ImplicitLayers")) {
        $l = Get-ItemProperty $k -ErrorAction SilentlyContinue
        if ($l) { "$k"; $l.PSObject.Properties | Where-Object { $_.Name -notlike "PS*" } | ForEach-Object { "  $($_.Name) = $($_.Value)" } }
    }
    ""
    "== Vulkan drivers Windows lists"
    Get-ChildItem "HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}" -ErrorAction SilentlyContinue | ForEach-Object {
        $v = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue
        if ($v.VulkanDriverName) { "$($v.DriverDesc): $($v.VulkanDriverName)" }
    }
    ""
    "== programs running that draw over games or record them"
    Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match "RTSS|MSIAfterburner|obs|Discord|steam|GameBar|NVIDIA|nvcontainer|nvsphelper|RadeonSoftware|AMDRSServ|ReShade|SpecialK|lossless|Overwolf|fraps|PresentMon|CapFrameX" } |
        Sort-Object ProcessName -Unique | ForEach-Object { $_.ProcessName }
}
Save "vulkaninfo.txt" {
    $vi = Get-Command vulkaninfo.exe -ErrorAction SilentlyContinue
    if (-not $vi) { $vi = Get-Command vulkaninfoSDK.exe -ErrorAction SilentlyContinue }
    if ($vi) { & $vi.Source --summary } else { "no vulkaninfo.exe on this PC (the graphics driver usually brings one)" }
}
# dxdiag: Windows' own report (displays, drivers, DirectX features); it takes up to a minute
$dx = Join-Path $sys "dxdiag.txt"
try {
    $p = Start-Process -FilePath "dxdiag.exe" -ArgumentList "/dontskip", "/t", "`"$dx`"" -PassThru
    if (-not $p.WaitForExit(120000)) { $p.Kill(); "dxdiag did not finish in two minutes" | Out-File (Join-Path $sys "dxdiag-failed.txt") }
} catch { "dxdiag: $($_.Exception.Message)" | Out-File (Join-Path $sys "dxdiag-failed.txt") }

# --- what the game's folder holds ---
Say "Gathering what the game's folder holds ..."
$top = $gameDir
if ((Split-Path -Leaf $gameDir) -eq "game") { $top = Split-Path -Parent $gameDir }
Save "game-folder.txt" {
    "the game's folder: $top"
    ""
    Get-ChildItem -LiteralPath $top -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch "\\(toolchain|work|update)\\" } | ForEach-Object {
        "{0,12}  {1:yyyy-MM-dd HH:mm}  {2}" -f $_.Length, $_.LastWriteTime, $_.FullName.Substring($top.Length)
    }
    ""
    "== SHA-256 of the programs"
    Get-ChildItem -LiteralPath $top -Recurse -File -Include *.exe, *.dll -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch "\\(toolchain|work|update)\\" } | ForEach-Object {
        "$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)  $($_.FullName.Substring($top.Length))"
    }
}
# the player's own settings and logs, read only
$own = Join-Path $work "players-own"
New-Item -ItemType Directory -Force -Path $own | Out-Null
foreach ($n in @("vf4ft.log", "launcher.log", "launcher-upscaler.txt", "game\nvidia-dlss\.vf4ft-sha256", "game\amd-fsr\.vf4ft-sha256", "nvidia-dlss\.vf4ft-sha256", "amd-fsr\.vf4ft-sha256", "user\settings.txt", "user\vf4ft.log", "game\vf4ft.log", "game\user\settings.txt", "game\user\vf4ft.log", "version.txt", "game\version.txt")) {
    $f = Join-Path $top $n
    if (Test-Path -LiteralPath $f) { Copy-Item -LiteralPath $f -Destination (Join-Path $own ($n -replace "\\", "_")) }
}
# the icons the programs carry, as Windows shows them for the files
try {
    Add-Type -AssemblyName System.Drawing
    Get-ChildItem -LiteralPath $top -Recurse -File -Include vf4ft.exe, vf4ft-launcher.exe -ErrorAction SilentlyContinue | ForEach-Object {
        $ico = [System.Drawing.Icon]::ExtractAssociatedIcon($_.FullName)
        if ($ico) { $ico.ToBitmap().Save((Join-Path $sys ("icon-of-" + $_.BaseName + ".png")), [System.Drawing.Imaging.ImageFormat]::Png) }
    }
} catch { "icons: $($_.Exception.Message)" | Out-File (Join-Path $sys "icons-failed.txt") }

# --- the cases ---
$list = $builtin
if ($Cases) {
    if (-not (Test-Path -LiteralPath $Cases)) { Say "No cases file $Cases"; exit 1 }
    $list = Get-Content -LiteralPath $Cases | Where-Object { $_.Trim() -and -not $_.Trim().StartsWith("#") }
    Copy-Item -LiteralPath $Cases -Destination (Join-Path $work "cases-file.txt")
}
$want = @()
if ($Only) { $want = $Only -split "," | ForEach-Object { $_.Trim() } }
$summary = Join-Path $work "cases.txt"
"case | exit code | seconds | how it ended" | Out-File $summary -Encoding utf8
if (-not $NoRun) {
    foreach ($line in $list) {
        $part = $line -split "\|", 4
        if ($part.Count -lt 3) { continue }
        $name = $part[0].Trim()
        if ($want.Count -and ($want -notcontains $name)) { continue }
        $secs = [int]$part[1]
        $opts = $part[2].Trim()
        $sets = ""
        if ($part.Count -ge 4) { $sets = $part[3] }
        if (Get-Process -Name "vf4ft" -ErrorAction SilentlyContinue) {
            "$name | - | - | skipped: a game is running already (close it and run the script again)" | Out-File $summary -Append -Encoding utf8
            Say "Case ${name}: skipped, a game is running already."
            continue
        }
        $dir = Join-Path $work "case-$name"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        New-Item -ItemType File -Force -Path (Join-Path $dir "kofi-notice") | Out-Null       # no first-start notice
        $text = @("layout = 3", "renderer = gpu", "lighting = gpu", "picture = 4:3", "scale = 2", "sound = off", "cards = off",
                  "network = off", "region = usa", "window = 960", "fullscreen = off")
        if ($sets) { $text += ($sets -split "\+" | ForEach-Object { $_.Trim() }) }
        # (ASCII, no byte order mark: the game reads the file as it is)
        [System.IO.File]::WriteAllLines((Join-Path $dir "settings.txt"), $text, (New-Object System.Text.ASCIIEncoding))
        Copy-Item -LiteralPath (Join-Path $dir "settings.txt") -Destination (Join-Path $dir "settings-as-asked.txt")
        # (a "/" ends the folder's name: a "\" before the closing quote would swallow the quote)
        $u = ($dir -replace "\\", "/") + "/"
        $argline = "--user `"$u`" --log `"$(Join-Path $dir 'vf4ft.log')`" --silent $opts --frames $frames"
        Say "Case $name (up to $secs s) ..."
        $t0 = Get-Date
        $how = "ended by itself"
        $code = "-"
        try {
            $p = Start-Process -FilePath $exe -ArgumentList $argline -WorkingDirectory $dir -PassThru
            if ($p.WaitForExit($secs * 1000)) { $code = $p.ExitCode }
            else {
                $how = "still running after $secs s: stopped by the script"
                try { $p.Kill() } catch {}
                Start-Sleep -Seconds 2
            }
        } catch { $how = "did not start: $($_.Exception.Message)" }
        $took = [int]((Get-Date) - $t0).TotalSeconds
        "$name | $code | $took | $how" | Out-File $summary -Append -Encoding utf8
        "the command line: `"$exe`" $argline" | Out-File (Join-Path $dir "command.txt") -Encoding utf8
        # the pictures as PNG files (a tenth of the size)
        Get-ChildItem -LiteralPath $dir -Filter *.bmp -ErrorAction SilentlyContinue | ForEach-Object {
            try {
                $b = New-Object System.Drawing.Bitmap $_.FullName
                $b.Save(($_.FullName -replace "\.bmp$", ".png"), [System.Drawing.Imaging.ImageFormat]::Png)
                $b.Dispose()
                Remove-Item -LiteralPath $_.FullName
            } catch {}
        }
        # Windows' own word on a crash of the game during the case
        try {
            Get-WinEvent -FilterHashtable @{ LogName = "Application"; StartTime = $t0 } -ErrorAction SilentlyContinue |
                Where-Object { $_.Message -match "vf4ft" } | Select-Object -First 5 |
                ForEach-Object { "$($_.TimeCreated) $($_.ProviderName) $($_.Id)"; $_.Message; "" } |
                Out-File (Join-Path $dir "windows-events.txt") -Encoding utf8
        } catch {}
        Say "  $how; exit code $code; $took s"
    }
}

# --- names out, and the zip ---
Get-ChildItem -LiteralPath $work -Recurse -File -Include *.txt, *.log -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        $t = [System.IO.File]::ReadAllText($_.FullName)
        $n = $t
        if ($env:COMPUTERNAME -and $env:COMPUTERNAME.Length -ge 3) { $n = $n -ireplace [regex]::Escape($env:COMPUTERNAME), "PC-NAME" }
        # (the profile folder's name is often the person's full name, and not the user name)
        $leaf = Split-Path -Leaf $env:USERPROFILE
        if ($leaf -and $leaf.Length -ge 3) { $n = $n -ireplace [regex]::Escape($leaf), "USER" }
        if ($env:USERNAME -and $env:USERNAME.Length -ge 3) { $n = $n -ireplace [regex]::Escape($env:USERNAME), "USER" }
        if ($n -ne $t) { [System.IO.File]::WriteAllText($_.FullName, $n) }
    } catch {}
}
$ended = Get-Content -LiteralPath $summary -ErrorAction SilentlyContinue
$zip = Join-Path $Out "vf4ft-test-$stamp.zip"
try {
    Compress-Archive -Path (Join-Path $work "*") -DestinationPath $zip -Force
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    Say ""
    Say "Done. Everything is in one file:"
    Say "  $zip"
} catch {
    Say "The zip could not be written ($($_.Exception.Message)). The files are in $work"
}
$ended | ForEach-Object { Say $_ }
