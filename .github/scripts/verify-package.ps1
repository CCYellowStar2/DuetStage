param(
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Archive
)
$ErrorActionPreference = 'Stop'
$manifest = Get-Content manifest.json -Raw | ConvertFrom-Json
$entries = Get-Content dist/pluginmaster.json -Raw | ConvertFrom-Json -NoEnumerate
$entry = $entries[0]
$url = "https://github.com/CCYellowStar2/DuetStage/releases/download/v$Version/$($manifest.id)-$Version.zip"
if ($entries -isnot [array] -or $entries.Count -ne 1 -or $entry.InternalName -cne $manifest.id -or
    $manifest.version -cne $Version -or $entry.Version -cne $Version -or
    $entry.DownloadLinkInstall -cne $url -or $entry.DownloadLinkUpdate -cne $url -or
    $entry.ApiMajor -ne $manifest.api.major -or 'nte' -notin $entry.Games) {
    throw 'Release metadata mismatch.'
}

$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path $Archive).Path)
try {
    $files = @('manifest.json','plugin.dll','locales/zh-CN.json','profile/compatibility.profile.json','package.sha256')
    $names = $zip.Entries | ForEach-Object { $_.FullName.Replace('\','/') }
    if (Compare-Object $files $names -CaseSensitive) { throw 'Unexpected ZIP layout.' }
    foreach ($file in $zip.Entries) {
        if (!$file.Length) { throw "Empty entry: $($file.FullName)" }
        if ($file.FullName -eq 'manifest.json') {
            $reader = [IO.StreamReader]::new($file.Open())
            try { $json = $reader.ReadToEnd() } finally { $reader.Dispose() }
            if ($json.Trim() -cne (Get-Content manifest.json -Raw).Trim()) {
                throw 'Packaged manifest differs from the release source.'
            }
        }
    }
} finally {
    $zip.Dispose()
}
Write-Host "Verified $Archive for $Version"
