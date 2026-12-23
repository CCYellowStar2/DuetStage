param([Parameter(Mandatory)][string]$PluginTool)

$ErrorActionPreference = 'Stop'
$tool = (Get-Command $PluginTool -CommandType Application).Source
$package = Join-Path $PSScriptRoot 'build/package/DuetStage'
$dist = Join-Path $PSScriptRoot 'dist'
$manifest = Get-Content "$package/manifest.json" -Raw | ConvertFrom-Json
$id = $manifest.id
$version = $manifest.version
$archive = "$id-$version.zip"
$repo = 'https://github.com/CCYellowStar2/DuetStage'
$url = "$repo/releases/download/v$version/$archive"

& $tool validate $package
if ($LASTEXITCODE) { throw '插件校验失败' }
New-Item -ItemType Directory -Path $dist -Force | Out-Null
$staging = Join-Path $PSScriptRoot "build/packed/$version"
& $tool pack $package --output $staging
if ($LASTEXITCODE) { throw '插件打包失败' }
Compress-Archive -Path "$staging/$id/*" -DestinationPath "$dist/$archive" -Force

$entry = [ordered]@{
    Name = '双人舞台'
    InternalName = $id
    Version = $version
    Author = $manifest.author
    Punchline = '双人角色、动作、表情与镜头控制'
    Description = '需要支持双人舞台 IPC 的 BetterPose 和 CharacterStudio，动作库需另行准备'
    Games = $manifest.games
    ApiMajor = $manifest.api.major
    RepoUrl = $repo
    DownloadLinkInstall = $url
    DownloadLinkUpdate = $url
}
ConvertTo-Json -InputObject @($entry) | Set-Content "$dist/pluginmaster.json" -Encoding utf8NoBOM
