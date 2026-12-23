# DuetStage · 双人舞台

面向 [Anomaly](https://github.com/AnomalyNTE/Anomaly) 的 NTE 第三方插件。可在同一面板选择两名角色、时装和配件，调整站位、关节与表情，播放双人动作并控制镜头、声音和表面效果。

## 在线安装

在 Anomaly 的 **Plugins → 第三方插件** 中启用第三方插件，添加并勾选以下插件源，点击 **应用**。

```text
https://raw.githubusercontent.com/CCYellowStar2/DuetStage/main/pluginmaster.json
```

刷新 **可用** 列表，安装「双人舞台」，再到 **已安装** 启用。后续版本可在 **更新** 中查看。已手动安装同一版本的用户可以直接继续使用。

## 依赖、手动安装与使用

1. 准备 Windows x64 版 Anomaly，启用支持双人舞台 IPC 的 BetterPose 和 CharacterStudio。接口变更见 [Anomaly PR #164](https://github.com/AnomalyNTE/Anomaly/pull/164)。旧版即使显示版本号 1.0.0，也可能缺少这些接口。
2. 将插件 ZIP 的内容解压至 `Anomaly/plugins/DuetStage/`，确认目录下直接包含 `manifest.json` 和 `plugin.dll`。插件 ID 为 `anomaly.duet-stage`，从开发版迁移时只保留一份插件。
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

## 生成分发包

使用 PowerShell 7 和从 Anomaly 源码构建的开发工具。

```powershell
./package.ps1 -PluginTool C:/Tools/anomaly-plugin.exe
```

脚本在 `dist/` 生成 ZIP 和对应的 `pluginmaster.json`。发布时将 ZIP 上传到版本对应的 GitHub Release，确认下载地址可用后再发布索引。

## 许可与来源

本项目采用 [AGPL-3.0-only](LICENSE)。`CameraDirector/` 中的镜头、文件选择模块及 `common/` 中的公共代码基于 [Anomaly](https://github.com/AnomalyNTE/Anomaly)，包含双人舞台所需的 IPC 接口。nlohmann/json 采用 [MIT 许可](nlohmann-json-LICENSE.txt)。
