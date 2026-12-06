# EP7HSL 034 / 1.1v034 自动动态范围优化（Area DR）

适用于 Olympus E-P7 原厂 1.1（build 1100）。COLOR 1–4 的曲线页新增 `Area DR` 的 `OFF / AUTO`，替代 HDR200 和 HDR400。两种旧档位在各自的 COLOR 预设中都读作 `AUTO`。

`AUTO` 使用 E-P7 原厂 Auto Gradation（阴影调整）做分区亮度处理，让逆光场景的暗部和亮部各自保留层次。普通快门仍是单张拍摄。E-P7 的分区处理和 X-T6 的场景识别算法各自由机身实现，试用版的取景和 JPEG 效果以实拍为准。参见 [E-P7 手册第 108 页](https://download.omsystem.com/pages/inst/ep7/manual_ep7_ENU.pdf#page=108) 和 [富士 X-T6 功能说明](https://www.fujifilm.com.cn/cn/zh-hans/news/detail/4107)。

## 刷入和试拍

1. 将包内 `install/DCOLYMP` 放到 SD 卡根目录，按既有流程刷入。开机后在机身版本页确认 `1.1v034`。[SD 卡刷入步骤](https://github.com/JDui/oly_fw_analysis_ep7/blob/ep7hsl-033/README.md#sd-卡刷入)
2. 选择 COLOR 1–4 中任一预设。从高光／阴影曲线页按两次 `INFO`，经中间调页进入 `Area DR`。转动任一拨轮选择 `AUTO`，短按 `OK` 保存并退出。选 `OFF` 或长按 `OK` 可关闭。
3. 选有亮窗和暗处物体的场景，固定曝光与白平衡，在同一个 COLOR 预设下拍 `OFF` 和 `AUTO` 两张 JPEG。比较暗部细节、窗外亮部过渡和整体反差。`V41` 或 `P41` 分别表示最近取景或拍摄任务收到了原厂 AUTO 参数。

回刷原厂 1.1 时，单独使用 `restore-stock/DCOLYMP`。

## 从源码构建

使用 E-P7 原厂 1.1 输入和 [015 基准](OFFLINE_CANDIDATE.md)，在[候选构建器](../../tools/ep7_highlight_candidate.py)和 [SD 封装工具](../../tools/ep7_highlight_sd_package.py)中选择 `--area-dr`。候选镜像用于离线验证，刷机使用封装后 `install/DCOLYMP` 中的升级文件。

## 验证记录

2026-12-06，用户确认 034 的 Area DR 在 E-P7 实机上的效果符合预期。定向离线回放确认取景和拍摄任务都收到对应的原厂灰阶参数，旧 HDR400 设置显示为 AUTO。SD 升级路由和 ZIP 回读通过。

## English

`Area DR` replaces HDR200 and HDR400 in the COLOR 1–4 tone control. Both saved strengths select `AUTO`. The setting uses the E-P7's native Auto Gradation (Shadow Adj) for regional brightness adjustment. Verify the rendering on your camera with two JPEGs of the same backlit scene at fixed exposure and white balance.

Install from `install/DCOLYMP` and confirm BODY version `1.1v034`. From Highlight & Shadow, press `INFO` twice to pass Midtone and reach `Area DR`. Turn either dial to choose `AUTO` and press `OK` briefly to save and exit. Select `OFF` or hold `OK` to turn it off. Use `restore-stock/DCOLYMP` for the original 1.1 firmware.

For a source build, supply the stock E-P7 1.1 input and the [015 baseline](OFFLINE_CANDIDATE.md). Select `--area-dr` in the [candidate builder](../../tools/ep7_highlight_candidate.py) and the [SD packaging tool](../../tools/ep7_highlight_sd_package.py). The install file is in the packaged `install/DCOLYMP` directory.

On 2026-12-06, the user confirmed the Area DR rendering on a physical E-P7. Targeted offline replay covered both live-view and still gradation parameters and the UI migration from HDR400 to AUTO. The SD update route and ZIP readback also passed.
