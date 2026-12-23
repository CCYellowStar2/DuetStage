param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'

if ($Version -notmatch '\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z') {
    throw 'Enter a version such as 1.0.1, without a v prefix.'
}
$manifest = Get-Content manifest.json -Raw | ConvertFrom-Json
$published = (Get-Content pluginmaster.json -Raw | ConvertFrom-Json)[0]
# The live index must keep the original ID until the first renamed ZIP is public.
$migrating = $published.InternalName -ceq 'anomaly.duet-stage' -and
    $published.Version -ceq '1.0.0' -and $manifest.id -ceq 'ccyellowstar2.duet-stage'
if ((!$migrating -and $published.InternalName -cne $manifest.id) -or $published.Version -ne $manifest.version) {
    throw 'The current manifest and published index disagree.'
}
if ([version]$Version -le [version]$published.Version) {
    throw "Version must be greater than $($published.Version)."
}
$manifest.version = $Version
$manifest | ConvertTo-Json -Depth 20 | Set-Content manifest.json -Encoding utf8NoBOM
