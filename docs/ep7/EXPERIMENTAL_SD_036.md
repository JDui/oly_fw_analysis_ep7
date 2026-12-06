# EP7HSL 036 / 1.1v036 手持 20M RAW

适用于 Olympus E-P7 原厂 1.1（build 1100）。035 的机身反馈为按 Rec 无反应，BODY 显示 `1.1M035`，按钮设置仍显示 HDR。036 修正了菜单实际读取的选项标签，并让 Rec 在拍摄时自行切换所需的电子连拍和 RAW。

## 刷入和试拍

1. 将包内 `install/DCOLYMP` 放到 SD 卡根目录，按原流程刷入。确认 BODY 显示 `1.1v036`。[SD 卡刷入步骤](https://github.com/JDui/oly_fw_analysis_ep7/blob/ep7hsl-033/README.md#sd-卡刷入)
2. 保持内置闪光灯收起。在 P/A/S/M 选任一种单张驱动，例如机械单张加 JPEG。按钮功能里的原 HDR 分配会显示为 **Handheld 20M**。
3. 对好焦后短按 Rec。相机会拍八帧并配准融合最多四张。到 SD 卡 `DCIM` 目录打开 `H` 开头的合成 ORF，再按一次普通快门核对单张保存格式。

`J036` 表示合成文件保存完成，`A036` 表示可配准的帧不足，`X036` 表示 RAW 或文件操作未完成。上一版的菜单和准入问题已在离线回放中复现并修正，实际机内成片仍待实拍。若原照片文件名已经以 `H` 开头，合成文件使用 `M` 开头。

回刷可使用 034 的试用包。恢复原厂 1.1 时用本包的 `restore-stock/DCOLYMP`。[034 试用说明](EXPERIMENTAL_SD_034.md)
