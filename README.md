# EP7HSL · Olympus PEN E-P7 直出增强固件

[最新发布 052](https://github.com/JDui/oly_fw_analysis_ep7/releases/tag/ep7hsl-052) · [下载 SD 卡刷包](https://github.com/JDui/oly_fw_analysis_ep7/releases/download/ep7hsl-052/EP7HSL-052-EXPERIMENTAL-SD.zip) · [English](#english)

**[052 试用说明](docs/ep7/EXPERIMENTAL_SD_052.md)** 开机时自动关闭 2× 数码远摄。手动开启后，将 2× 手持合成限制在每帧中央约 5M 的区域。4:3 下，普通 2× 和多帧 2× 的 RAW 有效区与 JPEG 均为 2592 × 1944。1× 仍可合成 20M。超解析拍摄期间临时关闭拍后回看，进度条随原厂 RAW 作业入队更新。成片、耗时和等待改善仍待实机确认。

[050 改动](docs/ep7/EXPERIMENTAL_SD_050.md) 已保留。修复了切换按钮功能时可能引起重启的帮助文字越界。Rec 和 AEL/AFL 可分别指定 Handheld 20M。静态 ORF 实际裁切后无法恢复画面外的完整原图。

## 项目介绍

EP7HSL 基于 Olympus PEN E-P7 原厂固件 1.1（build 1100），为日常直出增加 **内置闪光灯快门联动、HSL 色轮、自动动态范围增强**，并让 **Rec 或 AEL/AFL 键启动机内手持 RAW 多帧合成**。

### 内置闪光灯自动切换快门模式

平时街拍、室内抓拍可以一直用静音电子快门。进到昏暗室内，或遇到逆光人像需要给脸补一点光，只要弹起内置闪光灯，相机就会把静音单张、静音连拍或静音自拍临时切到**快门减震单张（♦）**。压回闪光灯后，机身恢复原来的静音档位，静音连拍也恢复原来的快慢档。弹灯期间每次按快门拍一张。[033 实机验证](docs/ep7/EXPERIMENTAL_SD_033.md)

### HSL 色轮

在原厂 COLOR 色轮中分别调整**色相、饱和度和明度**。例如，可以单独压低蓝天的明度、微调绿叶的色相，或降低过于抢眼的红色饱和度，再把效果直接保存到 JPEG。COLOR 1–4 各自保存设置。

### 自动动态范围增强（Area DR）

适合室内带亮窗、逆光人像和日光下明暗反差大的街景。AUTO 利用 E-P7 原厂 Auto Gradation 分区调整明暗，并在 046 的取景和机内 JPEG 显影中加入更缓的高光曲线，让亮部保留更充分的过渡。**约 14.8 档是待实测的 JPEG 场景范围估计**。这项调整发生在显影阶段，RAW 曝光和传感器的饱和点保持原厂行为。[034 实拍记录](docs/ep7/EXPERIMENTAL_SD_034.md) · [046 高光曲线](docs/ep7/EXPERIMENTAL_SD_046.md#auto-dr-高光)

下图上方为原厂直出，下方为早期 EP7HSL 高光增强直出。可以对照灯罩的亮部过渡和暗处人偶的细节。

![上方为原厂 JPEG，下方为早期 EP7HSL 高光增强 JPEG](docs/ep7/images/dynamic-range-stock-vs-ep7hsl.jpg)

### 手持多帧合成

短按一次指定键，机身进行四次电子快门曝光，利用手持时的自然微移，从四帧中选出三帧做亚像素配准，在 Bayer RAW 数据上重建图像。4:3 下，1× 输出约 20M，2× 输出约 5M。选 RAW 画质即可保存可后期处理的合成 ORF。适合静物、建筑或夜景等能保持构图和主体稳定的场景。

手持合成最多由三个处理器分段重建，并在平移配准失败时尝试拟合小幅旋转。2× 下仍采集四帧，配准与合成只处理中央 2592 × 1944 区域。选择其他画幅时，保存的有效像素会进一步减少。

## 功能用法

### 闪光灯联动

在 P／A／S／M 档选择带 **♥** 的静音驱动。弹起内置闪光灯，确认驱动图标切到 **♦ 减震单张**，按平时的方式拍摄。补光结束后压回闪光灯，即可继续使用原来的静音驱动。

### HSL 色轮

1. 将机身前方的色彩控制拨杆切到 **COLOR**，进入原厂色轮。
2. 按删除键（垃圾桶键）依次切换 **S 饱和度 → L 明度 → H 色相 → S**。
3. 前拨轮选择色区，后拨轮调整数值，INFO 切换单一色区与 ALL。H 和 L 的范围均为 −5 至 +5。
4. 短按 OK 退出，长按 OK 复位当前轴。

### 自动动态范围增强

1. 选择 **COLOR 1–4** 中任一预设，进入原厂高光／阴影曲线页。
2. 按两次 **INFO**，经过中间调页进入 **Area DR**。
3. 转动任一拨轮选择 **AUTO**，短按 **OK** 保存并退出。选择 **OFF** 或长按 **OK** 可关闭。旧版保存的 HDR200、HDR400 在此页读作 AUTO。
4. 可固定构图、曝光和白平衡，各拍一张 OFF 和 AUTO 的 JPEG，比较亮处纹理和暗处细节。

### Handheld 20M 按键设置

1. 收起内置闪光灯，在 **P／A／S／M** 档选择机械单张、减震单张或静音单张。在按钮功能里把 **Rec（◎功能）或 AEL/AFL** 分配给 **Handheld 20M**。
2. 需要合成 ORF 时，将画质设为 **RAW** 或 **RAW+JPEG**。半按实体快门对焦，松开后保持构图，短按一次指定键。
3. 第四次曝光时会启动进度条。拍完可以松开按键，等相机完成合成和写卡再关机或取卡。平时仍可通过实体快门正常拍摄。
4. 052 在三帧配准和采样条件满足后按当前画质保存，RAW+JPEG 输出一组同号文件。处理结束后半按并松开快门，可将分段计时导出到卡根目录的 EP7TIME.CSV。[052 试用说明与机身报码](docs/ep7/EXPERIMENTAL_SD_052.md)

## 刷机指南

**仅适用于 Olympus PEN E-P7 原厂固件 1.1（build 1100）。** 052 为试用固件。刷机或运行异常可能导致黑屏、重启或相机无法使用，回刷依赖机身的 SD 更新入口仍可用。

1. 下载并解压 **EP7HSL-052-EXPERIMENTAL-SD.zip**，准备电量充足的电池。[下载 052](https://github.com/JDui/oly_fw_analysis_ep7/releases/tag/ep7hsl-052)
2. 将包内 `install/DCOLYMP` 文件夹复制到 SD 卡根目录，确认文件位于 `SD:/DCOLYMP/E1429999.BIN`。
3. 相机关机后插卡，**按住 OK 开机**，指示灯亮起后松开 OK。更新期间保持供电，勿取卡。
4. 等 **AF 指示灯由常亮转为快速闪烁**，关机并取出刷机卡，再正常开机。首次开机在版本菜单确认 **BODY 1.1v052**。
5. 要回刷原厂 1.1，将卡上的更新目录替换为包内 `restore-stock/DCOLYMP`，重复上述开机更新步骤。卡上每次只放一套更新文件。

## 前置项目鸣谢

- 感谢 **fishcu** 的奥林巴斯固件逆向研究、工具及 PEN-F HSL 实现，为 E-P7 的 HSL 适配提供基础。[oly_fw_analysis](https://github.com/fishcu/oly_fw_analysis)
- 感谢 **cakelesscoder、piratenpanda** 和 Caduceus 项目贡献者的 E-P7 High Res 研究与实现。EP7HSL 的手持功能借用了其拍摄、进度显示和 RAW 记录接入，并使用本项目的手持配准与重建流程。[Caduceus High Res](https://github.com/cakelesscoder/caduceus-ep7/pull/75) · [Apache 2.0 鸣谢](prototypes/ep7_rec_handheld/NOTICE)
- 感谢提供 E-P7 实拍样片、试刷和操作反馈的用户。[E-P7 研究记录](docs/ep7/README.md) · [权利与来源](RIGHTS-AND-PROVENANCE.md)

## English

[052 trial notes](docs/ep7/EXPERIMENTAL_SD_052.md) switches digital telephoto off at startup. When enabled, it merges the central 2592 × 1944 Bayer region at 2×. Single shots and multi-frame shots at 2× target the same 5 MP JPEG and active RAW area in 4:3. At 1× the composite remains 20 MP. The burst temporarily disables image review and tracks RAW queue progress. It retains the [050 changes](docs/ep7/EXPERIMENTAL_SD_050.md) for menu text, independent button assignments and permanent ORF cropping. Camera verification is pending.

EP7HSL is experimental firmware for the **Olympus PEN E-P7** based on stock firmware 1.1 (build 1100). [Release 052 and SD package](https://github.com/JDui/oly_fw_analysis_ep7/releases/tag/ep7hsl-052)

### Features and controls

- **Built-in flash drive switching.** Keep the camera in silent drive for everyday shooting. Raise the flash for indoor or backlit fill and the camera temporarily uses anti-shock single drive. Lower the flash to restore the previous silent drive, including the original burst speed. [Camera confirmation in 033](docs/ep7/EXPERIMENTAL_SD_033.md)
- **HSL color wheels.** Open the COLOR wheel and press Delete to cycle through Saturation, Lightness and Hue. Select a sector with the front dial and adjust with the rear dial. INFO switches between one sector and ALL. Press OK to exit or hold OK to reset the current axis. COLOR 1–4 store settings independently.
- **Automatic dynamic range enhancement.** In a COLOR 1–4 profile, open Highlight & Shadow and press INFO twice to reach **Area DR**. Turn either dial to select AUTO and press OK. The mode combines local tone adjustment with a gentler highlight curve for live view and JPEG. The estimate of about 14.8 stops of scene range in JPEG awaits measurement. [Area DR in 046](docs/ep7/EXPERIMENTAL_SD_046.md#auto-dr-高光)
- **Handheld 20M.** Lower the flash, select single drive in P/A/S/M and assign **Handheld 20M** to Rec or AEL/AFL. Select RAW or RAW+JPEG for a composite ORF. Half-press the shutter to focus, release it and press the assigned button once. The camera takes four exposures and combines three frames. At 2× it uses only the central 5 MP for alignment and reconstruction. Half-press and release the shutter after writing finishes to export EP7TIME.CSV.

### Install from SD

1. Extract **EP7HSL-052-EXPERIMENTAL-SD.zip** and charge the battery. Copy `install/DCOLYMP` to the SD card root so the update file is at `SD:/DCOLYMP/E1429999.BIN`.
2. With the camera off, insert the card. Hold **OK** while turning the camera on. Release OK when the indicator lights. Keep the camera powered and the card inserted during the update.
3. When the AF indicator changes from steady to rapid blinking, turn the camera off, remove the update card, and start normally. Confirm **BODY 1.1v052** in the version menu.
4. To reinstall stock 1.1, replace the update directory on the card with `restore-stock/DCOLYMP` and repeat the procedure. Flashing can leave the camera unusable. Stock restoration requires a working SD update path.

### Acknowledgments

Thanks to fishcu for firmware research, tools and the PEN-F HSL implementation, to the Caduceus contributors for E-P7 High Res capture and record integration, and to the users who tested on camera. [Upstream project](https://github.com/fishcu/oly_fw_analysis) · [Caduceus High Res](https://github.com/cakelesscoder/caduceus-ep7/pull/75) · [Rights and provenance](RIGHTS-AND-PROVENANCE.md)
