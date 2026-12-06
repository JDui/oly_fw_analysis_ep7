# EP7HSL 038 手持 20M RAW 试用版

适用于 Olympus E-P7 原厂 1.1（build 1100）。037 实拍保存了八张原始 ORF，BODY 显示 `1.1X037`。038 修正了记录任务编号的准入条件和取消表索引检查，并在合成期间显示进度条。条形进度随配准、合成行数、压缩和写卡推进，处理完成或退出时清除。[同机型的显示方案](https://github.com/piratenpanda/caduceus-ep7/blob/ep7-highres/docs/HIGH_RES.md)

## 刷入和试拍

1. 将压缩包内的 `install/DCOLYMP` 复制到 SD 卡根目录，按原流程刷入。确认 BODY 显示 `1.1v038`。[SD 卡刷入步骤](https://github.com/JDui/oly_fw_analysis_ep7/blob/ep7hsl-033/README.md#sd-卡刷入)
2. 收起内置闪光灯，在 P/A/S/M 任一单张驱动下确认 Rec 分配为 **Handheld 20M**。对有清晰纹理的静物对焦，短按一次 Rec，观察连拍后的进度条，等它消失并完成写卡。
3. 在 SD 卡的 `DCIM` 目录打开以 `H` 开头的合成 ORF。如果参考帧已经以 `H` 开头，合成文件以 `M` 开头。预期同时保留一张原始参考 ORF，成功时 BODY 显示 `1.1J038`。

若找不到合成文件，请在再次按 Rec 前记录完整 BODY 版本号和本次新增的 ORF 数。原有报码沿用 [037 说明](EXPERIMENTAL_SD_037.md) 中的字母。`Z038` 表示记录任务编号超出原厂范围，`O038` 表示参考文件头未能分配内存。

已离线回放原厂取消表读取、合成与写盘调用，以及进度条的双缓冲绘制和清除。038 的机内成片、进度条可见性和耗时仍待实拍。

可用 034 的试用包回刷。恢复原厂 1.1 时使用本包的 `restore-stock/DCOLYMP`。[034 试用说明](EXPERIMENTAL_SD_034.md)
