param([Parameter(Mandatory)][string]$Version, [switch]$DryRun)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

./.github/scripts/set-version.ps1 -Version $Version
$tag = "v$Version"
$id = (Get-Content manifest.json -Raw | ConvertFrom-Json).id
$archive = "$id-$Version.zip"
./.github/scripts/verify-package.ps1 -Version $Version -Archive "dist/$archive"
Copy-Item dist/pluginmaster.json pluginmaster.json
git config user.name 'github-actions[bot]'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
git add -- manifest.json pluginmaster.json
git diff --cached --check
git commit -m "Release DuetStage $tag"
if ($DryRun) {
    git show --stat -1
    return
}

# Keep the public index on the previous version until the new asset is verified.
git fetch origin main --tags
if ((git rev-parse origin/main) -ne $env:GITHUB_SHA) {
    throw 'main has moved. Start a fresh run from main.'
}
if (git tag --list $tag) {
    if ((git rev-parse "$tag^{tree}") -ne (git rev-parse 'HEAD^{tree}') -or
        (git rev-parse "$tag^") -ne $env:GITHUB_SHA) {
        throw "Tag $tag already belongs to a different release."
    }
} else {
    git tag $tag
    git push origin "refs/tags/$tag"
}

$releases = gh release list --limit 100 --json tagName | ConvertFrom-Json
if ($tag -notin $releases.tagName) {
    $notes = @'
在 Anomaly 的「Plugins → 第三方插件」中添加以下插件源，刷新「可用」并安装双人舞台。

https://raw.githubusercontent.com/CCYellowStar2/DuetStage/main/pluginmaster.json

需要支持双人舞台 IPC 的 BetterPose 与 CharacterStudio，动作库和音频需另行准备。

从 v1.0.0 升级时，请先停用旧插件 anomaly.duet-stage，再从「可用」安装 ccyellowstar2.duet-stage。保留原设置的方法见仓库 README 的迁移说明。
'@
    $notes | gh release create $tag --draft --verify-tag --title "双人舞台 $tag" --notes-file -
}
$release = gh release view $tag --json isDraft,assets | ConvertFrom-Json
if ($release.isDraft) {
    if ($archive -notin $release.assets.name) { gh release upload $tag "dist/$archive" }
    gh release edit $tag --draft=false
}
$asset = (gh release view $tag --json assets | ConvertFrom-Json).assets |
    Where-Object name -eq $archive
$url = (Get-Content pluginmaster.json -Raw | ConvertFrom-Json)[0].DownloadLinkInstall
if (!$asset -or $asset.url -cne $url) { throw 'Missing release asset.' }
$download = "dist/downloaded-$archive"
Invoke-WebRequest $url -OutFile $download -MaximumRetryCount 4 -RetryIntervalSec 5 -TimeoutSec 60
if ("sha256:$((Get-FileHash $download).Hash)" -ne $asset.digest) {
    throw 'Public download hash mismatch.'
}
./.github/scripts/verify-package.ps1 -Version $Version -Archive $download
git push origin "refs/tags/${tag}:refs/heads/main"
Write-Host "Published $url"
