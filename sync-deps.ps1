#requires -Version 7.4
[CmdletBinding()]
param([string]$Upstream, [switch]$Check)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$lockPath = Join-Path $PSScriptRoot 'deps.lock.json'
$lock = Get-Content $lockPath -Raw | ConvertFrom-Json -AsHashtable
$changes = @()
$updates = @{}
$ipc = @()

function Get-Declarations([string]$text) {
    # Highlight named declarations. Any change to an IPC header still requires review.
    $pattern = '(?ms)^(?:struct|enum(?: class)?|using|inline constexpr Endpoint)\s+(\w+).*?(?=^(?:struct|enum|using|inline constexpr Endpoint|static_assert|namespace)\b|\z)'
    $result = @{}
    foreach ($m in [regex]::Matches($text.Replace("`r", ''), $pattern)) {
        $result[$m.Groups[1].Value] = $m.Value
    }
    return $result
}

if (!$Upstream) {
    $Upstream = Join-Path $PSScriptRoot 'build/anomaly-upstream.git'
    $url = "https://github.com/$($lock.upstream).git"
    if (!(Test-Path $Upstream)) {
        git clone -q --bare --depth=1 --filter=blob:none --branch main $url $Upstream
    } else {
        git -C $Upstream fetch -q --depth=1 origin '+refs/heads/main:refs/heads/main'
    }
}
$revision = git -C $Upstream rev-parse --verify 'HEAD^{commit}'
$paths = @($lock.files.Keys | ForEach-Object { "plugins/$_" }) + @($lock.sdk.Keys)
$objects = @{}
foreach ($line in git -C $Upstream ls-tree $revision -- $paths) {
    if ($line -notmatch '^(100644 blob|040000 tree) ([0-9a-f]{40})\s+(.+)$') {
        throw "Unexpected upstream entry: $line"
    }
    $objects[$Matches[3]] = $Matches[2]
}

foreach ($path in @($lock.sdk.Keys)) {
    if (!$objects[$path]) { throw "Missing SDK directory: $path" }
    if ($objects[$path] -ne $lock.sdk[$path]) {
        $changes += "SDK: $path"
        $lock.sdk[$path] = $objects[$path]
    }
}

$temp = New-Item -ItemType Directory -Path (Join-Path $PSScriptRoot "build/sync-$([guid]::NewGuid())")
try {
    foreach ($path in @($lock.files.Keys)) {
        if ($path -notmatch '^(common|CameraDirector)/[\w-]+\.(hpp|cpp)$') { throw "Unexpected path: $path" }
        $destination = Join-Path $PSScriptRoot $path
        $hash = $objects["plugins/$path"]
        $pending = $lock.pending.files -contains $path
        if (!$hash) {
            if ($pending) { continue }
            throw "Upstream file removed or renamed: $path"
        }
        if ($pending) {
            $changes += "PR #$($lock.pending.pull) -> main: $path"
            $lock.pending.files = @($lock.pending.files | Where-Object { $_ -ne $path })
        }
        if ($hash -eq $lock.files[$path]) { continue }

        $local = git -C $PSScriptRoot hash-object --path=$path -- $path
        if ($local -ne $lock.files[$path] -and $local -ne $hash) {
            throw "Local changes in $path. Resolve before syncing."
        }
        $staged = Join-Path $temp.FullName ([IO.Path]::GetFileName($path))
        git -C $Upstream cat-file blob $hash > $staged
        if ((git hash-object --no-filters -- $staged) -ne $hash) { throw "Invalid blob: $path" }
        $updates[$destination] = $staged
        $lock.files[$path] = $hash
        $changes += "Source: $path"
        if ($path -match '(_ipc|face_presets)\.hpp$') {
            $before = Get-Declarations (Get-Content $destination -Raw)
            $after = Get-Declarations (Get-Content $staged -Raw)
            $names = @($before.Keys) + @($after.Keys) | Sort-Object -Unique |
                Where-Object { $before[$_] -cne $after[$_] }
            $ipc += "$path $($names -join ', ')".Trim()
        }
    }
    if (!$changes.Count) {
        Write-Host "Dependencies current at $revision (pending files: $($lock.pending.files.Count))"
        return
    }
    foreach ($change in $changes) { Write-Host $change }
    if ($ipc.Count) { Write-Warning "IPC review required: $($ipc -join '; ')" }
    if ($Check) { return }

    $lock.revision = $revision
    if ($lock.pending -and !$lock.pending.files.Count) { $lock.Remove('pending') }
    $stagedLock = Join-Path $temp.FullName 'deps.lock.json'
    $lock | ConvertTo-Json -Depth 5 | Set-Content $stagedLock -Encoding utf8NoBOM
    # Publish the lock last. A retry accepts files already at the target hash.
    foreach ($dest in $updates.Keys) {
        [IO.File]::Move($updates[$dest], $dest, $true)
    }
    [IO.File]::Move($stagedLock, $lockPath, $true)
    Write-Host "Synced $revision"
} finally {
    $temp.Delete($true)
}
