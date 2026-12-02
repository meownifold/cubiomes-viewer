# 为新 Minecraft 版本创建配置

确认新版本沿用某个内置版本的生成算法后，复制 [compatible-version.json](examples/compatible-version.json)。修改 `id` 和 `displayName`，把 `generatorVersion` 填为已验证兼容的内置版本名称。例如，`"26.2"` 让查看器通过随包 cubiomes 的 26.2 生成器采样地图。版本对主世界气候噪声和群系分配的调整，可以用 `noiseParameters`、`biomeTable` 和 `biomeOverrides` 描述。

将 JSON 保存到 `%LOCALAPPDATA%\CubiomesViewer\Profiles\` 并在 WinUI 查看器中重载配置。也可以直接在查看器里打开一个 JSON 文件。每个文件定义一个版本。目录加载按文件名顺序处理，遇到错误会显示文件名和原因，其余有效配置仍可选。

| 字段 | 含义 |
| --- | --- |
| `schemaVersion` | 必填，当前为整数 `1`。 |
| `id` | 必填，唯一标识，允许英文字母、数字以及 `.`、`-`、`_`。大小写视为相同，内置版本名已占用。 |
| `displayName` | 必填，版本选择器中的名称。 |
| `generatorVersion` | 必填，内置版本的名称，大小写须一致。 |
| `dimensions` | 可选维度列表，支持 `overworld`、`nether` 和 `end`。默认启用该生成器支持的全部维度。 |
| `defaultY` | 默认查询高度，以方块计。默认为 `64`，输入范围为 −2048 到 2047。 |
| `defaultScale` | 每像素方块数，可以是 `1`、`4`、`16`、`64` 或 `256`，默认 `4`。 |
| `largeBiomes` | 默认 `false`，设为 `true` 时启用原生生成器的大型生物群系选项。 |
| `enableStructures` | 自定义版本默认 `false`。确认结构放置及其地形、生物群系条件也沿用基础版本后，可以设为 `true`。 |
| `noiseParameters` | 可选，覆盖现代主世界各气候噪声源的资源名、起始八度及振幅。 |
| `biomeTable` | 可选，相对配置目录的 JSON 路径，引用现代主世界的完整六维最近邻群系表。 |
| `biomeOverrides` | 可选，最多 256 条现代主世界生物群系规则，见下文。 |

## 用 26.2 噪声生成此仓库的 26.3 主世界群系图

在查看器中打开 [map-26.3-from-26.2.json](examples/map-26.3-from-26.2.json)。这个配置组合了 26.2 生成器和仓库 `btree263.h` 中标注为 26.3-1 快照的完整最近邻决策树。移动配置时请一起复制 [tables/btree263.json](examples/tables/btree263.json)，保留 `tables` 子目录。表文件所在的子目录也可容纳其他版本，不会被列作可选版本。

验证坐标为种子 `-3829811542736183482`，主世界 `X=68148, Y=77, Z=80990`，普通生物群系模式。内置 26.2 返回平原（ID 1），该配置和仓库内置 26.3 都应得到 `dappled_forest`（ID 188）。配置补充了它的资源名 `minecraft:dappled_forest` 和地图颜色 `#EB9234`。

可从经过验证的 cubiomes 头文件导出新表。在仓库根目录运行下面的命令，即可重新生成示例的表文件。对目标版本新增的群系，可多次传入 `--biome ID 资源名 颜色`。

```powershell
python winui/Profiles/tools/export_biome_table.py cubiomes/tables/btree263.h winui/Profiles/examples/tables/btree263.json --biome 188 minecraft:dappled_forest '#EB9234'
```

表的 `order` 是分支数（2 至 16），`steps` 是 cubiomes 各层的步长并以 0 结尾。`parameters` 包含至多 256 对闭区间端点，按气候数值的 10000 倍记录为整数。`nodes` 使用 cubiomes 紧凑前序布局，每项是 16 位十六进制字符串。最低六个字节依次引用六个轴的参数区间；最高两个字节记录首子节点索引，或以 `FF` 和群系 ID 编码叶节点。可选的 `biomes` 数组中，每项包含 `id`、`name` 和 `color`。省略的 ID 使用基础引擎的命名及配色。

加载时会检查步长、区间、子节点指针、边界包围关系和节点可达性。`noiseParameters` 可以调整输入此表的气候值，`biomeOverrides` 中命中的规则优先于表内结果。三者都要求主世界的 1.18 或更新生成器，并关闭结构查询。

## 生成算法相同，噪声参数发生变化

[noise-parameters.json](examples/noise-parameters.json) 将 26.2 普通世界的温度起始八度从 −10 改为 −11，沿用原资源名和振幅。在同一种子、坐标和缩放下，切换这个配置并查看温度图，可以看到温度带尺度的变化。把示例的 `firstOctave` 改回 −10，即可复现该生成器的普通世界温度参数。

每条记录覆盖一个 `channel`，可选 `temperature`、`humidity`、`continentalness`、`erosion`、`shift` 或 `weirdness`，每个通道只能出现一次。`shift` 控制生成群系时的坐标偏移，`depth` 由多个通道和高度共同计算。

- `noiseId` 是噪声种子的资源名。使用目标版本实际采用的资源名，例如湿度通道的普通世界资源名为 `minecraft:vegetation`。查看器将名称按 UTF-8 编码，计算 MD5，并按大端顺序读取两个 64 位种子盐值。
- `firstOctave` 是数组第一项对应的八度，取值 −16 至 0。`amplitudes` 按八度递增排列，有效长度为 1 至 16 项。每项在 0 至 16 之间，至少一项非零。八度高于 0 的位置只能填 0。
- 显式配置的通道始终使用填写的资源名、八度和振幅。即使切换大型生物群系，这些值也始终生效。其余通道遵循基础生成器和当前的大型生物群系设置。若需复现大型生物群系参数，请填写该模式实际的资源名与八度。

噪声配置仅用于 1.18 及以上的主世界。配置需要包含 `overworld` 并关闭 `enableStructures`。改变噪声会影响依赖该通道的生物群系归属；同一份配置也可以使用 `biomeOverrides` 为新气候结果指定群系。

## 气候相同，生物群系分配发生变化

[biome-overrides.json](examples/biome-overrides.json) 演示如何把一段低温、高湿区间映射为 `example:cool_wetlands`，并在地图上标为青色。示例中的区间和名称用于演示。适配真实版本时，请使用该版本的生物群系规则。

每条规则都需要资源名 `name`（如 `minecraft:plains` 或 `example:cool_wetlands`）和十六进制颜色 `color`（`#RRGGBB`）。可以为 `temperature`、`humidity`、`continentalness`、`erosion`、`depth`、`weirdness` 设置闭区间 `[min, max]`，单位为气候噪声值，最小步长 0.0001。省略的通道接受任意值。

查看器按数组顺序检查规则，所有已填写通道同时满足时即命中，采用第一条命中规则的名称和颜色。没有命中时使用基础生成器的群系结果。没有通道限制的规则会匹配所有点，适合作为列表末尾的兜底规则。规则仅用于 1.18 及以上的主世界，配置必须包含 `overworld` 并关闭 `enableStructures`。

规则匹配使用群系生成器在相应高度和坐标实际采样的六维气候值。气候图层展示单个噪声源的切片，其深度视图沿用原查看器的标准高度。新版本若改变底层噪声算法，或改用现有最近邻树及区间规则都无法表达的群系分配方法，需要实现相应的原生逻辑。
