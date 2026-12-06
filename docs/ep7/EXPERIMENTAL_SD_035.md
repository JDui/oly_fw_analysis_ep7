# EP7HSL 035 / 1.1v035 手持 20M RAW 试用固件

035 实机反馈中，Rec 原有分配仍显示 HDR，短按后 BODY 显示 `1.1M035`。请使用 [036 修正版](EXPERIMENTAL_SD_036.md)。

适用于 Olympus E-P7 原厂 1.1（build 1100）。Rec 按钮分配中的 HDR 已改为 **Handheld 20M**。按一次 Rec 发起八帧同曝光的电子快门序列。机身以首帧为参考，最多融合四帧，在 SD 卡上生成原生分辨率的合成 ORF。

## 刷入和试拍

1. 将包内 `install/DCOLYMP` 放到 SD 卡根目录，按既有流程刷入。用 BODY 版本页确认 `1.1v035`。[SD 卡刷入步骤](https://github.com/JDui/oly_fw_analysis_ep7/blob/ep7hsl-033/README.md#sd-卡刷入)
2. 在 P/A/S/M 下选 **静音单张（♥）和 RAW 单独保存**，在「按钮功能 → Rec（◎功能）」选择 **Handheld 20M**。在光线稳定的细节场景半按普通快门对焦，再按一次 Rec。拍摄期间保持构图，等待 SD 卡写入完成。
3. 在 SD 卡的 `DCIM` 目录检查合成 ORF。若参考帧是 `PC060010.ORF`，合成文件为 `HC060010.ORF`。若原图已用 `H` 作前缀，合成文件改用 `M`。相机回放主要显示参考帧。用能打开 E-P7 RAW 的软件核对合成 ORF，再按普通快门检查能否再次拍摄。

BODY 版本中的 `J035` 表示合成文件保存完成，`A035` 表示能配准的帧少于两张，`X035` 表示 RAW 帧或文件服务未能完成本次合成。当前配准处理小幅平移。机内实际处理时间、输出画质和连续使用待实机验证。

回刷可重新使用 034 的试用包。恢复原厂 1.1 时使用本包的 `restore-stock/DCOLYMP`。[034 说明](EXPERIMENTAL_SD_034.md)

## English

Assign **Handheld 20M** to Rec in P/A/S/M, select Silent Single and RAW-only, focus, then press Rec once. The 20 MP merged ORF is saved alongside the reference in `DCIM` with an `H` prefix, or `M` if the reference uses `H`. Review the merged ORF on a computer and confirm the camera can take another shot. This trial has no on-camera acceptance yet.
