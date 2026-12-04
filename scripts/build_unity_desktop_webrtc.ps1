#Requires -Version 5.1

[CmdletBinding()]
param(
    [string] $WorkDir = "$env:USERPROFILE\mediasfu-unity-desktop-build",
    [string] $DepotToolsDir = "",
    [string] $WebRtcCheckoutDir = "",
    [string] $WebRtcSourceDir = "",
    [string] $WebRtcBranch = "branch-heads/6151",
    [string] $WebRtcOutName = "out\mediasfu_win_x64_release",
    [string] $LibmediasoupclientSource = "",
    [string] $ArtifactDir = "",
    [string] $CipdCacheDir = "",
    [string] $ChromiumToolBinDir = "",
    [string] $ClangBasePath = "",
    [string[]] $GClientTargetOs = @("win"),
    [int] $Jobs = [Math]::Max(1, [Environment]::ProcessorCount),
    [switch] $SkipFetch,
    [switch] $SkipWebRtcBuild,
    [switch] $SkipMediasoupBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoDir = Resolve-Path (Join-Path $ScriptDir "..")
$WorkspaceDir = Resolve-Path (Join-Path $RepoDir "..")

if (-not $DepotToolsDir) {
    $DepotToolsDir = Join-Path $WorkDir "depot_tools"
}
if (-not $WebRtcCheckoutDir) {
    $WebRtcCheckoutDir = Join-Path $WorkDir "webrtc-desktop"
}
if ($WebRtcSourceDir -and -not $WebRtcCheckoutDir) {
    $WebRtcCheckoutDir = Split-Path -Parent $WebRtcSourceDir
}
if (-not $LibmediasoupclientSource) {
    $LibmediasoupclientSource = Join-Path $WorkspaceDir "mediasfu-mediasoup-client-android\mediasoup-client\deps\libmediasoupclient"
}
if (-not $ArtifactDir) {
    $ArtifactDir = Join-Path $WorkspaceDir "tmp\unity-native-desktop\win64"
}
if (-not $CipdCacheDir) {
    $CipdCacheDir = Join-Path $WorkDir "cipd-cache"
}

function Write-Step {
    param([string] $Message)
    Write-Host ""
    Write-Host "==> $Message"
}

function Require-Command {
    param([string] $Name)
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Required command '$Name' was not found on PATH."
    }
}

function Add-IfDirectoryExistsToPath {
    param([string] $PathToAdd)
    if ((Test-Path -LiteralPath $PathToAdd) -and ($env:PATH -notlike "*$PathToAdd*")) {
        $env:PATH = "$PathToAdd;$env:PATH"
    }
}

function Invoke-Checked {
    param(
        [string] $FilePath,
        [string[]] $Arguments,
        [string] $WorkingDirectory
    )

    Write-Host "[$WorkingDirectory] $FilePath $($Arguments -join ' ')"
    Push-Location $WorkingDirectory
    try {
        & $FilePath @Arguments
        if ($LASTEXITCODE -ne 0) {
            throw "Command failed with exit code ${LASTEXITCODE}: $FilePath $($Arguments -join ' ')"
        }
    }
    finally {
        Pop-Location
    }
}

function Find-FirstExistingPath {
    param([string[]] $Candidates)
    foreach ($Candidate in $Candidates) {
        if ([string]::IsNullOrWhiteSpace($Candidate)) {
            continue
        }
        if (Test-Path -LiteralPath $Candidate) {
            return (Resolve-Path $Candidate).Path
        }
    }
    return $null
}

function Get-ValidUnixTimestamp {
    param([string] $SourceDir)

    try {
        $GitTimestamp = (& git -C $SourceDir log -1 --format=%ct 2>$null)
        if ($LASTEXITCODE -eq 0 -and $GitTimestamp -match "^\d+$" -and [int64]$GitTimestamp -gt 0) {
            return [int64]$GitTimestamp
        }
    }
    catch {
        # Materialized checkouts may intentionally omit .git metadata.
    }

    return [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
}

function Write-LastChangeMetadata {
    param(
        [string] $LastChangeFilePath,
        [int64] $Timestamp,
        [string] $Revision = "0000000000000000000000000000000000000000"
    )

    $LastChangeYear = [DateTimeOffset]::FromUnixTimeSeconds($Timestamp).UtcDateTime.Year
    $LastChangeContents = @(
        "LASTCHANGE=$Revision"
        "LASTCHANGE_YEAR=$LastChangeYear"
        ""
    ) -join "`n"

    $LastChangeDirectory = Split-Path -Parent $LastChangeFilePath
    if ($LastChangeDirectory) {
        New-Item -ItemType Directory -Force -Path $LastChangeDirectory | Out-Null
    }

    Set-Content -LiteralPath $LastChangeFilePath -Value $LastChangeContents -Encoding ASCII
    Set-Content -LiteralPath "$LastChangeFilePath.committime" -Value "$Timestamp" -Encoding ASCII
}

function Apply-WebRtcWindowsCompatibilityPatches {
    param([string] $SourceDir)

    $PeerConnectionInterfaceHeader = Join-Path $SourceDir "api\peer_connection_interface.h"
    $MediaFactoryHeader = Join-Path $SourceDir "pc\media_factory.h"
    if ((-not (Test-Path -LiteralPath $PeerConnectionInterfaceHeader)) -or (-not (Test-Path -LiteralPath $MediaFactoryHeader))) {
        $HeaderText = $null
    }
    else {
        $HeaderText = [System.IO.File]::ReadAllText($PeerConnectionInterfaceHeader)
        if (-not $HeaderText.Contains('#include "pc/media_factory.h"')) {
            $MediaConfigInclude = '#include "media/base/media_config.h"'
            if (-not $HeaderText.Contains($MediaConfigInclude)) {
                throw "WebRTC compatibility patch could not find media_config include in $PeerConnectionInterfaceHeader"
            }

            $PatchedHeaderText = $HeaderText.Replace(
                $MediaConfigInclude,
                "$MediaConfigInclude`r`n#include `"pc/media_factory.h`"")

            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($PeerConnectionInterfaceHeader, $PatchedHeaderText, $Utf8NoBom)
            Write-Host "applied WebRTC Windows MediaFactory include compatibility patch"
        }
    }

    $WindowsToolchainBuildFile = Join-Path $SourceDir "build\toolchain\win\BUILD.gn"
    if (Test-Path -LiteralPath $WindowsToolchainBuildFile) {
        $WindowsToolchainText = [System.IO.File]::ReadAllText($WindowsToolchainBuildFile)
        if (-not $WindowsToolchainText.Contains("mediasfu_skip_vs_runtime_copy")) {
            $Marker = "# Copy the VS runtime DLL for the default toolchain to the root build directory"
            if (-not $WindowsToolchainText.Contains($Marker)) {
                throw "WebRTC compatibility patch could not find VS runtime copy marker in $WindowsToolchainBuildFile"
            }

            $PatchedWindowsToolchainText = $WindowsToolchainText.Replace(
                $Marker,
                "declare_args() {`r`n  mediasfu_skip_vs_runtime_copy = false`r`n}`r`n`r`n$Marker")
            $PatchedWindowsToolchainText = $PatchedWindowsToolchainText.Replace(
                "if (current_toolchain == default_toolchain) {",
                "if (current_toolchain == default_toolchain && !mediasfu_skip_vs_runtime_copy) {")

            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($WindowsToolchainBuildFile, $PatchedWindowsToolchainText, $Utf8NoBom)
            Write-Host "applied WebRTC Windows runtime copy compatibility patch"
        }
    }

    $CompilerBuildFile = Join-Path $SourceDir "build\config\compiler\BUILD.gn"
    if (Test-Path -LiteralPath $CompilerBuildFile) {
        $CompilerBuildText = [System.IO.File]::ReadAllText($CompilerBuildFile)
        $NarrowingCompatibilityComment = '# MediaSFU compatibility: suppress Clang narrowing diagnostics on legacy WebRTC branches.'
        if (-not $CompilerBuildText.Contains($NarrowingCompatibilityComment)) {
            $CompilerBuildPattern = 'if \(is_clang\) \{\r?\n\s+# Enable extra warnings for chromium_code when we control the compiler\.\r?\n\s+cflags \+= \[ "-Wextra" \]\r?\n\s+\}'
            $CompilerBuildReplacement = @(
                'if (is_clang) {'
                '      # Enable extra warnings for chromium_code when we control the compiler.'
                '      cflags += [ "-Wextra" ]'
                '      # MediaSFU compatibility: suppress Clang narrowing diagnostics on legacy WebRTC branches.'
                '      cflags += [ "-Wno-c++11-narrowing" ]'
                '    }'
            ) -join "`r`n"
            $PatchedCompilerBuildText = [System.Text.RegularExpressions.Regex]::Replace(
                $CompilerBuildText,
                $CompilerBuildPattern,
                $CompilerBuildReplacement,
                [System.Text.RegularExpressions.RegexOptions]::None)

            if ($PatchedCompilerBuildText -eq $CompilerBuildText) {
                throw "WebRTC compatibility patch could not find the chromium_code clang warning block in $CompilerBuildFile"
            }

            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($CompilerBuildFile, $PatchedCompilerBuildText, $Utf8NoBom)
            Write-Host "applied WebRTC Chromium warning compatibility patch"
        }
    }

    $GoogleTestBuildFile = Join-Path $SourceDir "third_party\googletest\BUILD.gn"
    if (Test-Path -LiteralPath $GoogleTestBuildFile) {
        $GoogleTestBuildText = [System.IO.File]::ReadAllText($GoogleTestBuildFile)
        $OriginalVisibilityLine = '  visibility = [ ":*" ]  # gmock also shares this config.'
        $PatchedVisibilityLine = '  visibility = [ ":*", "//testing/gmock:*", "//testing/gtest:*" ]  # gmock also shares this config.'
        $PublicVisibilityComment = '  # MediaSFU compatibility: leave gtest_config public for Chromium wrapper targets.'
        if ($GoogleTestBuildText.Contains($OriginalVisibilityLine)) {
            $GoogleTestBuildText = $GoogleTestBuildText.Replace($OriginalVisibilityLine, $PublicVisibilityComment)
            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($GoogleTestBuildFile, $GoogleTestBuildText, $Utf8NoBom)
            Write-Host "applied WebRTC googletest visibility compatibility patch"
        }
        elseif ($GoogleTestBuildText.Contains($PatchedVisibilityLine)) {
            $GoogleTestBuildText = $GoogleTestBuildText.Replace($PatchedVisibilityLine, $PublicVisibilityComment)
            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($GoogleTestBuildFile, $GoogleTestBuildText, $Utf8NoBom)
            Write-Host "applied WebRTC googletest visibility compatibility patch"
        }
    }

    $StatsCollectorSource = Join-Path $SourceDir "pc\stats_collector.cc"
    if (Test-Path -LiteralPath $StatsCollectorSource) {
        $StatsCollectorText = [System.IO.File]::ReadAllText($StatsCollectorSource)
        $StatsCollectorReplacements = @(
            @{
                Pattern = '(\{StatsReport::kStatsValueNameTotalAudioEnergy,\s*)info\.total_output_energy(\s*\},)'
                Replacement = '$1static_cast<float>(info.total_output_energy)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameTotalSamplesDuration,\s*)info\.total_output_duration(\s*\}\};)'
                Replacement = '$1static_cast<float>(info.total_output_duration)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameTotalAudioEnergy,\s*)info\.total_input_energy(\s*\},)'
                Replacement = '$1static_cast<float>(info.total_input_energy)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameTotalSamplesDuration,\s*)info\.total_input_duration(\s*\}\};)'
                Replacement = '$1static_cast<float>(info.total_input_duration)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameFramesDecoded,\s*)info\.frames_decoded(\s*\},)'
                Replacement = '$1static_cast<int>(info.frames_decoded)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameNacksReceived,\s*)info\.nacks_rcvd(\s*\},)'
                Replacement = '$1static_cast<int>(info.nacks_rcvd)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameFramesEncoded,\s*)info\.frames_encoded(\s*\},)'
                Replacement = '$1static_cast<int>(info.frames_encoded)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameHugeFramesSent,\s*)info\.huge_frames_sent(\s*\},)'
                Replacement = '$1static_cast<int>(info.huge_frames_sent)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameBytesReceived,\s*)info\.recv_total_bytes(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.recv_total_bytes)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameBytesSent,\s*)info\.sent_total_bytes(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_total_bytes)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNamePacketsSent,\s*)info\.sent_total_packets(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_total_packets)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameRtt,\s*)info\.rtt(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.rtt)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameSendPacketsDiscarded,\s*)info\.sent_discarded_packets(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_discarded_packets)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameSentPingRequestsTotal,\s*)info\.sent_ping_requests_total(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_ping_requests_total)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameSentPingRequestsBeforeFirstResponse,\s*)info\.sent_ping_requests_before_first_response(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_ping_requests_before_first_response)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameSentPingResponses,\s*)info\.sent_ping_responses(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.sent_ping_responses)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameRecvPingRequests,\s*)info\.recv_ping_requests(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.recv_ping_requests)$2'
            },
            @{
                Pattern = '(\{StatsReport::kStatsValueNameRecvPingResponses,\s*)info\.recv_ping_responses(\s*\},)'
                Replacement = '$1static_cast<int64_t>(info.recv_ping_responses)$2'
            }
        )

        $StatsCollectorChanged = $false
        foreach ($Replacement in $StatsCollectorReplacements) {
            $UpdatedStatsCollectorText = [System.Text.RegularExpressions.Regex]::Replace(
                $StatsCollectorText,
                $Replacement.Pattern,
                $Replacement.Replacement,
                [System.Text.RegularExpressions.RegexOptions]::None)
            if ($UpdatedStatsCollectorText -ne $StatsCollectorText) {
                $StatsCollectorText = $UpdatedStatsCollectorText
                $StatsCollectorChanged = $true
            }
        }

        if ($StatsCollectorChanged) {
            $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($StatsCollectorSource, $StatsCollectorText, $Utf8NoBom)
            Write-Host "applied WebRTC stats_collector narrowing compatibility patch"
        }
    }
}

function Import-VisualStudioBuildEnvironment {
    $VcVarsAll = Find-FirstExistingPath @(
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvarsall.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
    )

    if (-not $VcVarsAll) {
        throw "Visual Studio 2022 vcvarsall.bat was not found. Install the MSVC x64 toolchain before building libmediasoupclient on Windows."
    }

    Write-Host "importing Visual Studio build environment from $VcVarsAll"
    $EnvironmentLines = & cmd /c "`"$VcVarsAll`" x64 >nul && set"
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to import the Visual Studio x64 build environment from $VcVarsAll"
    }

    foreach ($Line in $EnvironmentLines) {
        $SeparatorIndex = $Line.IndexOf("=")
        if ($SeparatorIndex -le 0) {
            continue
        }

        [Environment]::SetEnvironmentVariable(
            $Line.Substring(0, $SeparatorIndex),
            $Line.Substring($SeparatorIndex + 1),
            "Process")
    }
}

function Ensure-GClientConfigForExistingWebRtcSource {
    param(
        [string] $CheckoutDir,
        [string] $SourceDir,
        [string[]] $TargetOs
    )

    $SourceLeaf = Split-Path -Leaf $SourceDir
    if ($SourceLeaf -ne "src") {
        throw "Existing WebRTC source must be named 'src' so its DEPS paths resolve correctly: $SourceDir"
    }

    $GClientFile = Join-Path $CheckoutDir ".gclient"
    if (Test-Path -LiteralPath $GClientFile) {
        return
    }

    $QuotedTargetOs = ($TargetOs | ForEach-Object { "'$_'" }) -join ", "
    $GClientText = @"
solutions = [
  {
    "name": "src",
    "url": None,
    "deps_file": "DEPS",
    "managed": False,
    "custom_deps": {},
    "custom_vars": {},
  },
]
target_os = [$QuotedTargetOs]
"@

    $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($GClientFile, $GClientText, $Utf8NoBom)
    Write-Host "created unmanaged gclient config for existing WebRTC source: $GClientFile"
}

if ($PSVersionTable.PSEdition -eq "Core" -and -not $IsWindows) {
    throw "This script builds the Windows x64 desktop dependency lane. Use build_unity_desktop_webrtc.sh on Linux."
}

Add-IfDirectoryExistsToPath "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
Add-IfDirectoryExistsToPath "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"

Require-Command git
Require-Command cmake

$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)
$DepotToolsDir = [System.IO.Path]::GetFullPath($DepotToolsDir)
$WebRtcCheckoutDir = [System.IO.Path]::GetFullPath($WebRtcCheckoutDir)
$UseExistingWebRtcSource = -not [string]::IsNullOrWhiteSpace($WebRtcSourceDir)
if ($UseExistingWebRtcSource) {
    $WebRtcSourceDir = [System.IO.Path]::GetFullPath($WebRtcSourceDir)
    $WebRtcCheckoutDir = Split-Path -Parent $WebRtcSourceDir
}
$LibmediasoupclientSource = [System.IO.Path]::GetFullPath($LibmediasoupclientSource)
$ArtifactDir = [System.IO.Path]::GetFullPath($ArtifactDir)
$CipdCacheDir = [System.IO.Path]::GetFullPath($CipdCacheDir)
if ($ChromiumToolBinDir) {
    $ChromiumToolBinDir = [System.IO.Path]::GetFullPath($ChromiumToolBinDir)
}
if ($ClangBasePath) {
    $ClangBasePath = [System.IO.Path]::GetFullPath($ClangBasePath)
}
if (-not $UseExistingWebRtcSource) {
    $WebRtcSourceDir = Join-Path $WebRtcCheckoutDir "src"
}
$WebRtcOutDir = Join-Path $WebRtcSourceDir $WebRtcOutName
$MediasoupBuildDir = Join-Path $WorkDir "build\libmediasoupclient-win64"
$DesktopClangCl = Find-FirstExistingPath @(
    $(if ($ChromiumToolBinDir) { Join-Path $ChromiumToolBinDir "clang-cl.exe" }),
    $(if ($ClangBasePath) { Join-Path $ClangBasePath "bin\clang-cl.exe" }),
    $(if ($ClangBasePath) { Join-Path $ClangBasePath "clang-cl.exe" })
)
$DesktopLldLink = Find-FirstExistingPath @(
    $(if ($ChromiumToolBinDir) { Join-Path $ChromiumToolBinDir "lld-link.exe" }),
    $(if ($ClangBasePath) { Join-Path $ClangBasePath "bin\lld-link.exe" }),
    $(if ($ClangBasePath) { Join-Path $ClangBasePath "lld-link.exe" })
)

if (-not (Test-Path -LiteralPath $LibmediasoupclientSource)) {
    throw "libmediasoupclient source directory not found: $LibmediasoupclientSource"
}

New-Item -ItemType Directory -Force -Path $WorkDir, $ArtifactDir, $CipdCacheDir | Out-Null

$env:DEPOT_TOOLS_WIN_TOOLCHAIN = "0"
$env:GYP_MSVS_VERSION = "2022"
$env:CIPD_CACHE_DIR = $CipdCacheDir
if ($UseExistingWebRtcSource) {
    $env:GIT_CONFIG_COUNT = "3"
    $env:GIT_CONFIG_KEY_0 = "safe.directory"
    # Chromium checkouts contain many nested git repositories. Keep this
    # process-scoped so we do not mutate the user's global git config.
    $env:GIT_CONFIG_VALUE_0 = "*"
    # The shared macOS checkout can expose executable-bit differences as dirty
    # tracked files when inspected from Windows. Ignore filemode for this run.
    $env:GIT_CONFIG_KEY_1 = "core.filemode"
    $env:GIT_CONFIG_VALUE_1 = "false"
    # SMB-backed Git checkouts can fail appending reflogs while gclient creates
    # temporary saved branches. Keep reflog updates off for this process only.
    $env:GIT_CONFIG_KEY_2 = "core.logAllRefUpdates"
    $env:GIT_CONFIG_VALUE_2 = "false"
}

Write-Step "Configuration"
Write-Host "workDir=$WorkDir"
Write-Host "depotToolsDir=$DepotToolsDir"
Write-Host "webrtcCheckoutDir=$WebRtcCheckoutDir"
Write-Host "webrtcSourceDir=$WebRtcSourceDir"
Write-Host "webrtcBranch=$WebRtcBranch"
Write-Host "webrtcOutDir=$WebRtcOutDir"
Write-Host "libmediasoupclientSource=$LibmediasoupclientSource"
Write-Host "artifactDir=$ArtifactDir"
Write-Host "cipdCacheDir=$CipdCacheDir"
if ($ChromiumToolBinDir) { Write-Host "chromiumToolBinDir=$ChromiumToolBinDir" }
if ($ClangBasePath) { Write-Host "clangBasePath=$ClangBasePath" }
if ($DesktopClangCl) { Write-Host "desktopClangCl=$DesktopClangCl" }
if ($DesktopLldLink) { Write-Host "desktopLldLink=$DesktopLldLink" }
Write-Host "gclientTargetOs=$($GClientTargetOs -join ',')"
Write-Host "jobs=$Jobs"

if (-not $SkipFetch) {
    Write-Step "Preparing depot_tools"
    if (-not (Test-Path -LiteralPath $DepotToolsDir)) {
        Invoke-Checked git @("clone", "https://chromium.googlesource.com/chromium/tools/depot_tools.git", $DepotToolsDir) $WorkDir
    }
    $env:PATH = "$DepotToolsDir;$env:PATH"

    Write-Step "Fetching WebRTC source"
    New-Item -ItemType Directory -Force -Path $WebRtcCheckoutDir | Out-Null
    if (-not $UseExistingWebRtcSource -and -not (Test-Path -LiteralPath $WebRtcSourceDir)) {
        Invoke-Checked fetch @("--nohooks", "webrtc") $WebRtcCheckoutDir
    }
    if (-not $UseExistingWebRtcSource) {
        Invoke-Checked git @("fetch", "origin") $WebRtcSourceDir
        Invoke-Checked git @("checkout", $WebRtcBranch) $WebRtcSourceDir
    }
    else {
        Ensure-GClientConfigForExistingWebRtcSource $WebRtcCheckoutDir $WebRtcSourceDir $GClientTargetOs
    }
    Invoke-Checked gclient @("sync", "--with_branch_heads", "--jobs", "$Jobs") $WebRtcCheckoutDir
    Invoke-Checked gclient @("runhooks") $WebRtcCheckoutDir
}
else {
    $env:PATH = "$DepotToolsDir;$env:PATH"
}
if ($ChromiumToolBinDir) {
    Add-IfDirectoryExistsToPath $ChromiumToolBinDir
}

if (-not (Test-Path -LiteralPath $WebRtcSourceDir)) {
    throw "WebRTC source directory not found: $WebRtcSourceDir"
}

Apply-WebRtcWindowsCompatibilityPatches $WebRtcSourceDir

$LastChangeFile = Join-Path $WebRtcSourceDir "build\util\LASTCHANGE"
$LastChangeCommitTimeFile = "$LastChangeFile.committime"
if (-not (Test-Path -LiteralPath $LastChangeCommitTimeFile)) {
    Write-Step "Generating Chromium LASTCHANGE metadata"
    try {
        Invoke-Checked python @("build\util\lastchange.py", "-o", "build\util\LASTCHANGE", "-s", ".") $WebRtcSourceDir
    }
    catch {
        $FallbackTimestamp = Get-ValidUnixTimestamp $WebRtcSourceDir
        Write-Host "lastchange.py could not read git metadata; writing fallback LASTCHANGE using timestamp $FallbackTimestamp"
        Write-LastChangeMetadata -LastChangeFilePath $LastChangeFile -Timestamp $FallbackTimestamp
    }
}
$LastChangeTimestamp = 0
if ((Test-Path -LiteralPath $LastChangeCommitTimeFile) -and [int64]::TryParse((Get-Content -LiteralPath $LastChangeCommitTimeFile -Raw).Trim(), [ref]$LastChangeTimestamp) -and $LastChangeTimestamp -gt 0) {
    Write-Host "lastChangeTimestamp=$LastChangeTimestamp"
}
else {
    $LastChangeTimestamp = Get-ValidUnixTimestamp $WebRtcSourceDir
    if (Test-Path -LiteralPath $LastChangeCommitTimeFile) {
        $LastChangeCommitTimeItem = Get-Item -LiteralPath $LastChangeCommitTimeFile
        if (($LastChangeCommitTimeItem.Attributes -band [System.IO.FileAttributes]::ReadOnly) -ne 0) {
            $LastChangeCommitTimeItem.Attributes = $LastChangeCommitTimeItem.Attributes -band (-bnot [System.IO.FileAttributes]::ReadOnly)
        }
    }
    Set-Content -LiteralPath $LastChangeCommitTimeFile -Value "$LastChangeTimestamp" -Encoding ASCII
    Write-Host "lastChangeTimestamp=$LastChangeTimestamp (fallback)"
}

$GnArgs = @(
    "is_debug=false",
    "is_component_build=false",
    "is_clang=true",
    'target_os=\"win\"',
    'target_cpu=\"x64\"',
    "rtc_include_tests=false",
    "rtc_build_examples=false",
    "rtc_build_tools=false",
    "rtc_use_h264=true",
    "rtc_include_builtin_audio_codecs=true",
    "rtc_enable_sctp=true",
    "use_rtti=true",
    "use_siso=false",
    "enable_rust=false",
    "symbol_level=0",
    "treat_warnings_as_errors=false",
    "mediasfu_skip_vs_runtime_copy=true"
)
if ($ClangBasePath) {
    $GnClangBasePath = $ClangBasePath.Replace("\", "/")
    $GnArgs += "clang_base_path=\`"$GnClangBasePath\`""
}
$GnArgs = $GnArgs -join " "

if (-not $SkipWebRtcBuild) {
    Write-Step "Building full desktop libwebrtc for Windows x64"
    Invoke-Checked gn @("gen", $WebRtcOutDir, "--args=$GnArgs") $WebRtcSourceDir
    Invoke-Checked ninja @("-C", $WebRtcOutDir, "-j", "$Jobs", "webrtc") $WebRtcSourceDir
}

$WebRtcLib = Find-FirstExistingPath @(
    (Join-Path $WebRtcOutDir "obj\libwebrtc.lib"),
    (Join-Path $WebRtcOutDir "obj\webrtc.lib")
)
if (-not $WebRtcLib) {
    throw "Expected a full desktop WebRTC static library at '$WebRtcOutDir\obj\libwebrtc.lib' or '$WebRtcOutDir\obj\webrtc.lib'."
}

$StagedWebRtcLib = Join-Path $ArtifactDir "libwebrtc.lib"
Copy-Item -LiteralPath $WebRtcLib -Destination $StagedWebRtcLib -Force
Write-Host "staged libwebrtc=$StagedWebRtcLib"

if (-not $SkipMediasoupBuild) {
    Write-Step "Building libmediasoupclient against the same WebRTC output"
    Import-VisualStudioBuildEnvironment
    Add-IfDirectoryExistsToPath "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
    Add-IfDirectoryExistsToPath "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
    if ($ChromiumToolBinDir) {
        Add-IfDirectoryExistsToPath $ChromiumToolBinDir
    }
    $DesktopArchiveTool = $null
    if ($DesktopClangCl) {
        $DesktopArchiveTool = Find-FirstExistingPath @(
            (Get-Command lib -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1),
            (Get-Command lib.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1),
            "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\lib.exe",
            "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\lib.exe",
            "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\lib.exe"
        )
        if (-not $DesktopArchiveTool) {
            throw "lib.exe was not available after importing the Visual Studio build environment."
        }
    }
    New-Item -ItemType Directory -Force -Path $MediasoupBuildDir | Out-Null
    $MediasoupCmakeArgs = @(
        "-S", $LibmediasoupclientSource,
        "-B", $MediasoupBuildDir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DMEDIASOUPCLIENT_BUILD_TESTS=OFF",
        "-DSDPTRANSFORM_BUILD_AUX_TARGETS=OFF",
        "-DLIBWEBRTC_INCLUDE_PATH:PATH=$WebRtcSourceDir",
        "-DLIBWEBRTC_LIBRARY_PATH:FILEPATH=$StagedWebRtcLib",
        "-DLIBWEBRTC_BINARY_PATH:PATH=$ArtifactDir"
    )
    if ($DesktopClangCl) {
        $MediasoupCmakeArgs += @(
            "-DCMAKE_C_COMPILER:FILEPATH=$DesktopClangCl",
            "-DCMAKE_CXX_COMPILER:FILEPATH=$DesktopClangCl",
            "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY",
            "-DCMAKE_AR:FILEPATH=$DesktopArchiveTool"
        )
        if ($DesktopLldLink) {
            $MediasoupCmakeArgs += "-DCMAKE_LINKER:FILEPATH=$DesktopLldLink"
        }
    }
    Invoke-Checked cmake $MediasoupCmakeArgs $WorkDir
    Invoke-Checked cmake @("--build", $MediasoupBuildDir, "--config", "Release") $WorkDir

    $MediasoupLib = Find-FirstExistingPath @(
        (Join-Path $MediasoupBuildDir "mediasoupclient.lib"),
        (Join-Path $MediasoupBuildDir "Release\mediasoupclient.lib")
    )
    $SdpTransformLib = Find-FirstExistingPath @(
        (Join-Path $MediasoupBuildDir "libsdptransform\sdptransform.lib"),
        (Join-Path $MediasoupBuildDir "deps\libsdptransform\sdptransform.lib"),
        (Join-Path $MediasoupBuildDir "Release\sdptransform.lib")
    )

    if (-not $MediasoupLib) {
        throw "mediasoupclient.lib was not produced under $MediasoupBuildDir"
    }
    if (-not $SdpTransformLib) {
        throw "sdptransform.lib was not produced under $MediasoupBuildDir"
    }

    Copy-Item -LiteralPath $MediasoupLib -Destination (Join-Path $ArtifactDir "mediasoupclient.lib") -Force
    Copy-Item -LiteralPath $SdpTransformLib -Destination (Join-Path $ArtifactDir "sdptransform.lib") -Force
}

$MetadataPath = Join-Path $ArtifactDir "BUILD_METADATA.md"
@"
# MediaSFU Unity Desktop WebRTC Dependencies

Platform: Windows x64
WebRTC branch: $WebRtcBranch
WebRTC out dir: $WebRtcOutDir
GN args:

``````
$GnArgs
``````

Staged artifacts:

- libwebrtc.lib
- mediasoupclient.lib
- sdptransform.lib

Codec notes:

- VP8, VP9, Opus, PCMU, and PCMA are included through WebRTC builtin codec factories.
- H264 is enabled through WebRTC's `rtc_use_h264=true` build arg and Chromium clang on Windows.
"@ | Set-Content -LiteralPath $MetadataPath -Encoding UTF8

Write-Step "Complete"
Write-Host "Artifacts staged in $ArtifactDir"
