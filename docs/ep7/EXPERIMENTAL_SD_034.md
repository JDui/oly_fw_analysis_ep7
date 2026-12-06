# EP7HSL 034 / 1.1v034 区域动态范围试用版

适用于 Olympus E-P7 原厂 1.1（build 1100）。COLOR 1–4 的曲线页新增 `Area DR` 的 `OFF / AUTO`，替代 HDR200 和 HDR400。两种旧档位在各自的 COLOR 预设中都读作 `AUTO`。

`AUTO` 使用 E-P7 原厂 Auto Gradation（阴影调整）做分区亮度处理，让逆光场景的暗部和亮部各自保留层次。普通快门仍是单张拍摄。E-P7 的分区处理和 X-T6 的场景识别算法各自由机身实现，试用版的取景和 JPEG 效果以实拍为准。参见 [E-P7 手册第 108 页](https://download.omsystem.com/pages/inst/ep7/manual_ep7_ENU.pdf#page=108) 和 [富士 X-T6 功能说明](https://www.fujifilm.com.cn/cn/zh-hans/news/detail/4107)。

## 刷入和试拍

1. 将包内 `install/DCOLYMP` 放到 SD 卡根目录，按既有流程刷入。开机后在机身版本页确认 `1.1v034`。[SD 卡刷入步骤](https://github.com/JDui/oly_fw_analysis_ep7/blob/ep7hsl-033/README.md#sd-卡刷入)
2. 在 COLOR 1–4 的高光／阴影控制中按 `INFO` 翻到 `Area DR`。拨轮选择 `OFF` 或 `AUTO`，长按 `OK` 复位为 `OFF`。
3. 选有亮窗和暗处物体的场景，固定曝光与白平衡，在同一个 COLOR 预设下拍 `OFF` 和 `AUTO` 两张 JPEG。比较暗部细节、窗外亮部过渡和整体反差。`V41` 或 `P41` 分别表示最近取景或拍摄任务收到了原厂 AUTO 参数。

回刷原厂 1.1 时，单独使用 `restore-stock/DCOLYMP`。

## 验证记录

2026-12-06，用户确认 034 的 Area DR 在 E-P7 实机上的效果符合预期。定向离线回放确认取景和拍摄任务都收到对应的原厂灰阶参数，旧 HDR400 设置显示为 AUTO。SD 升级路由和 ZIP 回读通过。

## English

`Area DR` replaces HDR200 and HDR400 in the COLOR 1–4 tone control. Both saved strengths select `AUTO`. The setting uses the E-P7's native Auto Gradation (Shadow Adj) for regional brightness adjustment. Verify the rendering on your camera with two JPEGs of the same backlit scene at fixed exposure and white balance.

Install from `install/DCOLYMP` and confirm BODY version `1.1v034`. Press `INFO` in the highlight/shadow control to reach `Area DR`. Turn either dial to select `OFF` or `AUTO`, or hold `OK` to return to `OFF`. Use `restore-stock/DCOLYMP` for the original 1.1 firmware.

On 2026-12-06, the user confirmed the Area DR rendering on a physical E-P7. Targeted offline replay covered both live-view and still gradation parameters and the UI migration from HDR400 to AUTO. The SD update route and ZIP readback also passed.
