# 机顶 TTL 单拍：离线配对

仅需 Python 3 标准库。配对命令复用同目录 `flash_timing.py` 的 `measure()`；如果两者分开放置，可把既有 `tools/` 加入 `PYTHONPATH`。原单拍 `measure` 和 QEMU `compare` 命令不变。

## 最短用法

内置合成示例，不需要输入文件：

```sh
python3 -B tools/flash_timing_pairs.py --demo
```

输出的 `synthetic` 为 `true`。例中的全按到主闪 A 为 42 ms、B 为 37 ms，差为 −5 ms，范围 [−7, −3] ms；JSON 统一使用 ns。

对真实观测，在 `A.json`、`B.json` 旁保存 `pairs.json` 并运行：

```json
{"synthetic":false,"pairs":[{"pair_id":"01","A":"A.json","B":"B.json"}]}
```
```sh
python3 -B tools/flash_timing_pairs.py pairs.json
```

每个文件就是原 `flash_timing.py measure` 的输入：`source` 为 `external`，`provenance` 写原始记录和 A/B 版本（每次曝光单独编号），`context` 写条件，`events` 写该次曝光已核证的观测。事件例如 `{"kind":"full","clock":"scope-1","time_ns":100000,"uncertainty_ns":500}`。`uncertainty_ns` 是时间戳误差上界，不是标准差；没有可核证的事件就省略，不填零。时钟 ID 指同一套已校准外部时基；不要给不同设备或未知时基复用同一 ID。不做跨时钟换算。缺一侧用 `null` 或省略该侧；不会按输入顺序猜配对。同一源文件不能重复使用（包括符号链接或硬链接）。单拍文件如有 `synthetic` 标记，必须与清单一致。

以下是同轮两侧均需填写的 `context` 示例；值仅示范格式，不能当成已核证设置：

```json
{
  "body_firmware":"MC892 V2.40", "body_id":"body-01", "lens":"lens-01@50mm",
  "lamp":"lamp-01", "card":"card-01", "condition_id":"scene-01-fixed",
  "trigger":"half-then-full", "position":"station-1",
  "flash_mount":"on_camera", "light_path":"direct", "metering_mode":"TTL",
  "sync_curtain":"first", "slow_sync":false, "red_eye_flash_mode":"off",
  "red_eye_removal":false, "hss":false, "wireless":false,
  "focus_mode":"AF-S", "starting_flash_ready":true, "drive_mode":"single",
  "exposure_settings":{"iso":100,"aperture":5.6,"shutter":"1/125"}
}
```

- `position` 是可重复定位的布置编号；`condition_id` 固定场景、距离、环境光与对焦起始状态。固件版本是固定的原厂基线；A/B 是显式指定的比较对象，不表示关闪/开闪。用 `provenance` 记待比较的版本或变量；把其他需要固定的条件（如附件、JPEG/RAW、机械快门）放入 `context`，有值则也参与严格匹配。未知不要写成有意义的值。
- 安装位、光路和 HSS 分开记：`flash_mount` 为 `on_camera` 或 `off_camera`；`light_path` 为 `direct`（直闪）或 `bounce`（跳闪）；有依据才填布尔 `hss`。离机、HSS、多个候选主闪、无线、起拍未回电及未确认条件整对排除，不进入机顶 TTL 汇总。明确标记的测光预闪和红眼脉冲不算主闪。不同光路即使在同一位置也不合并。

## 怎么读输出

| 指标 | 外部事件 |
| --- | --- |
| 对焦 | 半按 → AF 确认 |
| 全按等待 | 全按 → 首次测光预闪（不把红眼脉冲算作预闪） |
| 测光等待 | 首次测光预闪 → 测光完成 |
| 预闪后等待 | 首次测光预闪 → 唯一主闪 |
| 快门到主闪 | 全按 → 唯一主闪 |
| 快门到曝光 | 全按 → 曝光开始 |
| 机身就绪 | 曝光结束 → 机身就绪 |
| 灯回电 | 主闪 → 灯就绪 |

`pairs` 保留逐轮依据（来源、条件、通过后原始事件及 A/B 区间）。`excluded` 给出整对排除的侧别、字段和原因；符合条件但时序缺测的轮次仍保留。每个差值只用该指标两侧共四个同一时基的时间戳。缺端点、跨时钟、倒序或端点误差内无法确认先后时，该指标为 `UNKNOWN`，其余指标照常判定。全按到主闪以及全按到曝光开始直接测端点，不依赖中间事件；不能用各段统计量或跨不完整配对拼接总时延。不能用同步信号或主闪替代曝光开始，也不能从光脉冲推断测光完成。

`delta` 是 B−A（负值即 B 更短）。界限为 [B 下界 − A 上界, B 上界 − A 下界]；包含零时不宣称方向。按位置和完整条件分别汇总，每个指标仅用 A/B 均可用的轮次计算 A、B 和逐对差的中位数与 P95。中位数取中间值（偶数取中间两项平均）；P95 取有符号值升序的最近秩 `ceil(0.95*n)`。两者都不是两侧统计值相减，也不相加各段的统计值。误差上下界分别用同样的统计方法汇总，不是统计置信区间。检查 `n`、`missing_n`、`missing` 和整体 `excluded_n`；没有有效值时两种统计均为 `null`，小样本 P95 通常就是最大值。

本工具不采集、不改机内代码，也不以 MC892 V2.40 的 QEMU 快门或虚拟 I/O 日志代替实体光脉冲、曝光或就绪。功耗、温度及没有外部观测的实体时延均为 `UNKNOWN`。

运行六个定向用例：

```sh
python3 -B -m unittest discover -s tests/flash_timing -p test_pairs.py
```
