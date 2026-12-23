# DuetStage · 双人舞台

面向 [Anomaly](https://github.com/AnomalyNTE/Anomaly) 的 NTE 第三方插件。可在同一面板选择两名角色、时装和配件，调整站位、关节与表情，播放双人动作并控制镜头、声音和表面效果。

## 在线安装

在 Anomaly 的 **Plugins → 第三方插件** 中启用第三方插件，添加并勾选以下插件源，点击 **应用**。

```text
https://raw.githubusercontent.com/CCYellowStar2/DuetStage/main/pluginmaster.json
```

刷新 **可用** 列表，安装「双人舞台」，再到 **已安装** 启用。后续版本可在 **更新** 中查看。已手动安装同一版本的用户可以直接继续使用。

## 从 v1.0.0 迁移

v1.0.0 的插件 ID 为 `anomaly.duet-stage`。后续版本使用 `ccyellowstar2.duet-stage`，Anomaly 会将它识别为另一款插件。新版本发布后，先停用旧版，再从 **可用** 安装新版。订阅地址相同。

如需沿用原设置，请在退出游戏后将 `Anomaly/config/plugins/anomaly.duet-stage/config-duet-stage.settings.json` 复制到 `Anomaly/config/plugins/ccyellowstar2.duet-stage/`，目录不存在时先创建。若目标已有设置，请先确认要保留哪一份。启动游戏后只启用新版。

## 依赖、手动安装与使用

1. 准备 Windows x64 版 Anomaly，启用支持双人舞台 IPC 的 BetterPose 和 CharacterStudio。接口变更见 [Anomaly PR #164](https://github.com/AnomalyNTE/Anomaly/pull/164)。旧版即使显示版本号 1.0.0，也可能缺少这些接口。
2. 将插件 ZIP 的内容解压至 `Anomaly/plugins/DuetStage/`，确认目录下直接包含 `manifest.json` 和 `plugin.dll`。从开发版迁移时只保留一份插件。
3. 打开双人舞台，选择动作库的 `library.json`，保留配套数据文件的相对路径。可选声音资源放在同级 `audio/` 目录。
4. 选择主角、配角和动作，点击一键双人播放。

动作库、音频、游戏资源和两个后台插件需另行准备。

## 从源码构建

使用 Visual Studio 2022 C++ 工具、Windows SDK、CMake 3.24+ 和带有插件资源复制功能的 Anomaly SDK。可从 Anomaly 构建目录使用 `cmake --install <构建目录> --config RelWithDebInfo --component SDK --prefix C:/AnomalySDK` 导出 SDK。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/AnomalySDK
cmake --build build --config Release --target duet_stage
```

构建产物在 `build/package/DuetStage/`。首次配置会下载 nlohmann/json 3.11.3。离线构建可传入 `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=<本地依赖源码目录>`。

## 同步 Anomaly 公共依赖

使用 Git 和 PowerShell 7.4+。默认读取 Anomaly 官方仓库的 main 分支，缓存位于 `build/anomaly-upstream.git`。

```powershell
./sync-deps.ps1 -Check
./sync-deps.ps1
```

第一条只显示差异，第二条同步文件并更新 `deps.lock.json`。可加 `-Upstream C:/src/Anomaly` 读取本地仓库 HEAD。脚本按 Git 提交读取文件，工作区中未提交的内容不会被带入。目标文件有本地改动且与新旧快照都不符时，同步会停止。

锁文件记录上游提交、11 份源码的 Git 对象 ID 和 SDK 目录版本。来自 PR #164 的文件在进入 main 前保留当前快照，进入后逐个转为跟踪 main。IPC 头文件或表情通道变化会提示复核，并尽量列出变化的声明。合并前需人工确认字段顺序、端点编号和后台插件版本。

GitHub Actions 每周一 UTC 02:23 检查。检测到变化后，使用上游 SDK 编译 Windows x64 Release，通过后创建或更新待审核的 PR。手动运行 **Sync Anomaly dependencies** 可强制验证构建。构建失败时查看 Actions 日志。插件发布与依赖审核分开进行。

## 在 GitHub 发布新版

1. 把待发布的代码合并到 `main`，打开 [Release DuetStage](https://github.com/CCYellowStar2/DuetStage/actions/workflows/release.yml)，点击 **Run workflow**。
2. 选择 `main`，输入高于当前版本的三段版本号，例如 `1.0.1`。版本号由工作流写入清单、DLL 和订阅源。
3. 正式发布时保持「仅试运行」未勾选。勾选后只生成测试包，可在本次运行的 Artifacts 下载，保留 7 天。

工作流使用锁定的 Anomaly 提交构建打包工具和插件，校验 ZIP 后创建版本标签和 Release。公网下载校验通过后才更新主分支的 `manifest.json` 和 `pluginmaster.json`。如果上传后中断，且主分支仍在原提交，可重跑原任务复用同一标签和已上传的包。

## 本地生成分发包

使用 PowerShell 7 和从 Anomaly 源码构建的开发工具。

```powershell
./package.ps1 -PluginTool C:/Tools/anomaly-plugin.exe
```

脚本在 `dist/` 生成 ZIP 和对应的 `pluginmaster.json`。发布时将 ZIP 上传到版本对应的 GitHub Release，确认下载地址可用后再发布索引。

## 许可与来源

本项目采用 [AGPL-3.0-only](LICENSE)。`CameraDirector/` 中的镜头、文件选择模块及 `common/` 中的公共代码基于 [Anomaly](https://github.com/AnomalyNTE/Anomaly)，包含双人舞台所需的 IPC 接口。nlohmann/json 采用 [MIT 许可](nlohmann-json-LICENSE.txt)。
