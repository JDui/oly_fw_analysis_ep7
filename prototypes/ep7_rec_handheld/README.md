# E-P7 Rec 手持多帧 RAW 原型

039 的 Rec 按钮功能分配以 **Handheld 20M** 替换 HDR。按一次 Rec，沿用 E-P7 的八帧电子快门时序，在机内从最多七张输入中配准并融合最多四张，写出原生分辨率的 ORF。[039 试用说明](../../docs/ep7/EXPERIMENTAL_SD_039.md)

## 已实现

[`stack.c`](stack.c) 接收 E-P7 拍摄缓冲的 12-bit Bayer 数据。每行 8320 字节，每 10 像素占 16 字节，缓冲区为 5200 × 3904。调用端传入有效区的实际坐标。配准从九个区域估计全局平移，丢弃歧义或不一致的帧。融合保持 Bayer 相位，在奇数像素偏移处对同色像素插值。局部样本与参考帧差异过大时，该帧对该处不参与合成。有效区外的校准数据和打包填充沿用参考帧。

原型支持水平和垂直各 ±23 个像素的整数平移。旋转、透视变化和真实手持画质尚待验证。调用端需要独立持有全部输入和输出缓冲，避免同一物理缓冲的两个地址别名。`prepare` 返回 1 时只保留参考帧，写盘端可据此略过额外的合成 ORF。`merge_rows` 可按互不重叠的行范围调用，供机身分核执行。

[`test_stack.c`](test_stack.c) 使用全尺寸合成 Bayer 缓冲，验证两个带噪帧分别位移 `(8, −6)` 和 `(−5, 7)` 时的配准、不可配准帧的淘汰、局部运动回退，以及校准区和填充数据。桌面 ASan/UBSan 和 MN10300 交叉编译通过，尚无相机端耗时数据。

```sh
cc -O2 -std=c11 -Wall -Wextra -Werror stack.c test_stack.c -o /tmp/ep7-handheld
/tmp/ep7-handheld
mn10300-elf-gcc -Os -ffreestanding -fno-builtin -std=c11 -Wall -Wextra -Werror -c stack.c
```

## 机内接入和验证

- 复用 Rec 功能值 `473` 和带标记的原厂 `1007` 事件。P/A/S/M 的常用单张驱动在本次 Rec 拍摄期间临时启用电子连拍与 RAW，结束时按请求保存的参数恢复常规快门和画质。[现有 Rec 入口](../../docs/ep7/REC_HDR_024.md)
- [`camera.s`](camera.s) 和 [`camera.c`](camera.c) 复用 Caduceus 已实拍的帧组 `0x4f00`、原厂记录作业和 RAW 压缩服务 `0x60bb33f8`／`0x60bb34df`。参考帧照常保存。机内固件重用一张已保留的帧缓冲作为合成输出，写新文件时更新 ORF 图像数据长度。[同机型 High Res 实现](https://github.com/piratenpanda/caduceus-ep7/blob/ep7-highres/docs/HIGH_RES.md)
- 036 实机确认连拍写出八张原始 ORF。037 修正曝光任务读取的帧组标记和记录任务的 RAW 准入，按帧组内的实际句柄衔接后续作业。
- 038 修正原厂记录任务的编号判断，并在原有 GUI 层显示合成进度，处理结束后清除。
- 039 在原厂首个 RAW 记录作业中给帧表登记留出有限的等候时间，并按 RAW 和拍摄参数缓冲标记核对帧组。
- [`rec-handheld-probe.py`](../../research/ep7/rec-handheld-probe.py) 回放了原厂标签构造、临时电子 RAW、曝光缓存、八帧截点、RAW 作业交接和写盘调用。曝光完成、压缩器及 SD 写入由夹具模拟。真实手持配准、拍摄后继续操作和 ORF 文件需在相机上确认。

使用 `tools/ep7_highlight_candidate.py --rec-handheld` 构建 039 镜像，使用 `tools/ep7_highlight_sd_package.py --rec-handheld` 封装试用包。5000 万像素手持超解析还需要亚像素对齐和细节重建。
