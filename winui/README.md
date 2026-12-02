# Cubiomes Viewer · WinUI 3

Windows x64 桌面版，使用仓库中的 cubiomes 生成 Minecraft Java 版地图。主窗口可选择种子、版本、维度、Y 高度和地图比例。滚轮以指针为中心缩放，拖动平移，单击查询方块坐标和群系。现代主世界另有温度、湿度、大陆性、侵蚀、深度和奇异性六个噪声图层。

## 运行

在发布目录中启动 `CubiomesViewer.exe`。本仓库的发布命令将程序和依赖放在 `build/WinUI3/` 下。将程序复制到另一台电脑时，请复制整个目录。要求 Windows 10 版本 2004 或更新版本，x64。

## 通过配置适配新版本

1. 复制 [版本复用示例](https://github.com/meownifold/cubiomes-profile/blob/744f140024abd91d9f44ff210e8a906b7e44e65b/examples/compatible-version.json)，填写新版本的 `id`、`displayName` 和已验证兼容的 `generatorVersion`。
2. 如果现代主世界的噪声参数变化，在 [噪声参数示例](https://github.com/meownifold/cubiomes-profile/blob/744f140024abd91d9f44ff210e8a906b7e44e65b/examples/noise-parameters.json) 的基础上修改资源名、起始八度和振幅。群系的气候区间及配色见 [群系规则示例](https://github.com/meownifold/cubiomes-profile/blob/744f140024abd91d9f44ff210e8a906b7e44e65b/examples/biome-overrides.json)。
3. 如果更新的是整张群系参数表，可用 [26.3 群系表示例](https://github.com/meownifold/cubiomes-profile/blob/744f140024abd91d9f44ff210e8a906b7e44e65b/examples/map-26.3-from-26.2.json)。它从 26.2 生成器取得气候值，再按 26.3 的外部数据表查找群系。复制该示例时一起复制相邻的 `tables` 目录。
4. 在地图设置的配置菜单中打开 JSON，也可以把配置放在 `%LOCALAPPDATA%\CubiomesViewer\Profiles\` 并重载。选择配置后，地图、方块查询、群系统计和种子搜索都会使用同一份配置。

新版本的结构放置需要单独验证。自定义配置默认关闭结构查询。修改噪声或群系分配后，旧版结构算法对群系及地形的判断也可能改变。[完整配置说明](https://github.com/meownifold/cubiomes-profile/blob/744f140024abd91d9f44ff210e8a906b7e44e65b/PROFILES.md)

所用 cubiomes 子模块已修正 26.2 群系表中的两个越界子节点索引。回归测试检查整张表的节点和区间。

## 地图和搜索

- 从结构列表选择要在地图上标出的结构，单击标记可查看坐标。导出 PNG 会保存当前图层与结构标记。
- “分析与搜索”可以统计当前视野各群系的采样占比、查找匹配的采样点和列出结构。选中结果可定位回地图。种子搜索在给定的 X、Y、Z 处逐个检查一段连续的 64 位种子。
- “搜索会话”使用原版后端执行已有的条件树、48 位发生器和 Lua 筛选。窗口可以打开 Qt 条件编辑器，选择会话与结果文件，查看进度并停止。它按会话内的版本运行，WinUI 的 JSON 配置适用于 WinUI 原生地图与分析搜索。源码目录已有的 Qt 程序会被自动检测，单独分发时可手动选择 `cubiomes-viewer.exe`。

## 从源码构建

安装支持 .NET 8 的 .NET SDK、Windows SDK、CMake、Ninja 和 **x64 MinGW-w64 GCC**，将 `cmake`、`ninja` 和 `gcc` 放入 PATH。使用含 `cubiomes/generator.c` 的完整检出。从仓库根目录运行以下 PowerShell 命令。

```powershell
dotnet publish winui/CubiomesViewer.csproj -c Release -r win-x64 --self-contained true -o build/WinUI3
& .\build\WinUI3\CubiomesViewer.exe
```

项目使用 CMake 构建原生 DLL，NuGet 还原 Windows App SDK。发布同时包含 .NET 和 Windows App SDK 运行时。[微软的应用分发说明](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/unpackage-winui-app)

可分别运行原生生成器和配置回归测试。

```powershell
cmake -S winui/native -B build/winui-native -G Ninja -DCMAKE_C_COMPILER=gcc -DCMAKE_BUILD_TYPE=Release -DCV_BUILD_TESTS=ON
cmake --build build/winui-native
ctest --test-dir build/winui-native --output-on-failure
dotnet run --project components/cubiomes-profile/tests/ProfileChecks.csproj
dotnet run --project winui/tests/MapChecks.csproj -- build/WinUI3
```
