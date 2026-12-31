# 闪光时差的离线核对

## 相机里的数字闪灯回报

使用 `python3 tools/build_lutista.py --build-only --with-flash` 选择独立的
`FLASH.S1P`，占用 7 号槽。需要配套 CORE 和 TOOLS，普通构建不打包，
无插件时「闪光灯设置」行自动隐藏。两套界面共享相同数据和开关。

进入「TOOLS → 闪光灯设置 → 回电提示」。初始关闭。开启后只显示机身
通过数字热靴收到的回电状态。机身未确认数字会话时没有就绪提示。
刚连接、校验失败或超过 320 ms 没有新的有效状态时显示「待回报」。
320 ms 是显示有效期。灯的真实回电时间取决于电量和输出功率。
就绪仅指热靴上设备的回报，不能推断无线从灯或主闪已出光。
模式判断在有新回复时才更新，TTL 类表示协议分类，仍需在灯上确认。

环境光取景与配方叠加由单独的取景模块提供。
[回电图标与最近 12 拍](FLASH_LOG.md)可分别开启。

## 单拍与成对观测

[机内计时及电脑端读取](FLASH_LOG.md)记录应用层的三个阶段。

相同曝光条件下的 A/B 对比请看[配对命令和输入格式](../tools/flash_timing_pairs.md)。

从本地明确标注的单次曝光记录计算时间间隔。它不访问相机，不调整闪光策略。需要 Python 3，在仓库根目录运行。

```sh
python3 -B tools/flash_timing.py measure observation.json
```

`observation.json` 最小示例只检查格式，所有时间均应为 UNKNOWN。

```json
{"source":"external","provenance":"替换为观察记录编号","context":{},"events":[]}
```

每个事件需要 `kind`、`clock`、`time_ns` 和 `uncertainty_ns`。以 `EVENTS` 和 `REQUIRED_CONTEXT` 为准。灯和机身的就绪事件要分别记录。不要用照片编码回调替代曝光、主闪或写卡完成。

红眼脉冲和测光预闪需分开标记。时钟不同、事件缺失、顺序不可信或存在多个主闪时，保留无法判定的结果。仅在明确排除 HSS 且主闪唯一时解释主闪间隔。查阅 [DC-S1 说明书](https://eww.pavc.panasonic.co.jp/dscoi/DC-S1/P_PP/DC-S1_DVQP1869ZG_full_web_eng.pdf) 第 219 至 223 页核对模式和同步设置。

如已有同一 QEMU 快门场景的两个软件日志，可用 `python3 -B tools/flash_timing.py compare before/guest.log after/guest.log` 核对按键内容及虚拟配置 I/O。仅在检查快门保存修复时追加 `--expect-deferred`。回放结果不包含物理时延。
