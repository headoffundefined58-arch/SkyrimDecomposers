# 天际的分解者 (SkyrimDecomposers)

Skyrim SE/AE 沉浸式击杀生态拓展 SKSE 插件。

## 概念

社区暴力血腥模组（Maximum Carnage、Next-Gen Decapitations、VioLens、DF 等）打出来的真实 3D 碎肉、内脏、头颅、断肢，不再永远留在地上：附近的食肉与食腐野兽会痴迷地奔过去，**一口一口把这些碎肉啃小、吃干净**，最后在原地留下粪便。食草动物不碰肉。

## 为什么是通用方案

不同血腥模组生成碎肉的方式各异（HAZD 危险物、STAT/MSTT 物件、ARTO 附加物、动态生成的引用），没有统一 API。本插件不依赖任何模组的 C++ 接口，而是**扫描玩家附近的世界引用，按三层信号通用识别碎肉**：

1. **base form 的 EditorID 关键词**：`gore / guts / gored / blood / decap / head / limb / dismem / corpse / meat / flesh / chunk / entrail / bisect / debris / remain / organ` 等
2. **3D 模型节点名**（含子节点，有限深度）：同上关键词
3. **FormID 清单**：内置 MaximumCarnage.esp 的 186 个 HAZD 碎肉 FormID（按插件名解析，不受 load order 影响）+ ini 中 `sExtraGoreForms` 自定义条目

因此**无需为本插件适配每个血腥模组**——只要该模组生成的碎肉在 EDID 或模型名中带有血腥特征，就会自动被识别、被啃食、被吃干净。

## 渐进啃食（核心机制）

- 发现碎肉 → 食肉/食腐/杂食野兽按距离认领
- 靠近 → 按食性播放进食动画 → **逐帧缩小碎肉的 3D `local.scale`**（阶梯式，每口可见地小一圈）
- 缩到 0 → 禁用原引用 → 按概率在原地生成粪便（ fecal base object 由 ini 指定）
- 食客死亡/目标消失 → 释放认领，**保留已啃掉的缩小量**，下一只野兽接着吃

## 食性推理

| 食性 | 代表种族 | 行为 |
|---|---|---|
| 肉食 Carnivore | 狼、熊、剑齿虎、蜘蛛、查鲁斯、巨魔、龙、尸鬼、Falmer | 吃全部碎肉 |
| 食腐 Scavenger | Skeever、Hagraven、骷髅、僵尸 | 吃全部碎肉 |
| 杂食 Omnivore | 人形 NPC、野猪、Horker | 吃全部碎肉 |
| 草食 Herbivore | 鹿、麋、羊、马、牛、猛犸 | 不碰碎肉 |
| 不进食 None | 机械、幽灵、龙祭司、元素生物 | 无 |

## 模块

- `GoreScanner` — 通用碎肉识别、世界扫描、粪便收尾
- `FeedingAnimator` — 渐进啃食状态机
- `DietTable` — 食性推理
- `RemainsStore` — 模块间共享存储
- `Settings` — INI 配置
- `MCGoreForms.h` — 内置 MC 碎肉 FormID 快速通道

## 构建

本机无本地编译器（缺 cmake/MSVC/SDK），由 GitHub Actions 在 `windows-latest` 构建：
- CommonLibSSE-NG **v3.6.0**（固定 ref）
- `x64-windows-static-md` triplet（单文件 DLL，静态链接 spdlog/fmt）
- AE 1.6.x（Address Library）

## 安装与配置

1. 依赖：SKSE64、Address Library for SKSE Plugins
2. `SkyrimDecomposers.dll` / `.ini` / `.pdb` 放入 `Data/SKSE/Plugins/`
3. 开箱即用：默认识别所有带血腥特征的碎肉；可在 `SkyrimDecomposers.ini` 的 `[Feces]` 填 `uFecesForm` 启用粪便，在 `[ExtraGore]` 补充特殊模组的 FormID
4. MO2 中勾选启用
