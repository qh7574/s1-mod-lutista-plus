# Lutista+ (s1-mod-lutista+)

面向 **Panasonic Lumix DC-S1（MC892 / V2.40）** 的卡内 `.S1P` 插件运行时、光学仪器风格（Cine Rail）机身 UI 框架与创意 3D-LUT 实时调色/直出烘焙插件生态。

## 核心特性

- **零重刷机内固件**：完全兼容已刷入 DC-S1 实机的 Stage-1 引导底座（`S1___V24.bin`，`ABI 2.0`，256 KiB Stage-2 槽位 `0x00E00000..0x00E40000`）；内置 `dram_sleep` (`0x00384BC4`) 关机全量卸载钩子，支持开关机热唤醒与拔卡无痕回退纯原厂，无需抠电池。
- **卡端核心运行时 (`S1_DK.BIN`, ABI 2.2)**：
  - `s1_hook`：`%4 == 0` SMP 原子动态链式 Thumb-2 Hook 引擎 + 硬件红线防火墙。
  - `s1_kv`：A/B 乒乓掉电容灾 KV 配置存储（`S1_UD_A.BIN` / `S1_UD_B.BIN`，`"S1KV"` + `generation` + IEEE CRC32）。
  - `s1_key` + Touch：实体按键 / 拨轮 / 摇杆 / 屏幕状态服务、77.16 Hz 长按延迟判别（短按无损回注原厂）与 `0x005F1654` 原生 LCD 触摸管线（主菜单全交互零穿透、浮窗内交互/外透传）。
  - `s1_ui`：Cine Rail 菜单主面板（「设置 → 其他 → 在线使用手册」零改 NAND 入口）+ Live View 两行半透明快速浮窗（复用原厂 DMP OpenVG 1.1、18 项状态完整保存恢复、机内 FDL 矢量字库、大字号 UTF-8 双行 Toast、纯英文 4×10 键盘与锁定进度条）。
  - `s1_photo` + `s1_heap` + `s1_fs` + `s1_style`：Still-DAG `0x110B` 原子超节点序列化、CDU JPEG 入口精确单次烘焙规划器、3.06 MiB `07_postboot3` 回收大内存堆、exFAT/FAT32 + `LIST.TXT` 目录服务与照片格调安全切换。
- **官方卡内插件 (`*.S1P`)**：
  - `LUT.S1P`（Slot 0）：AVIO 硬件 9³ `0xBEEF` 乒乓实时监看（含回放防双重 LUT）、双 LUT 叠加、自定义预设组、三层格调联动、3-Core ThreadX SMP + NEON 17³/33³ 直出 JPEG 烘焙（Cached Pool 3 `flags=0x0400`）与异步批量高速缓存生成。
  - `BACKUP.S1P`（Slot 2）：只读数据安全备份插件。

## 工程文档索引 (`.docs/`)

- **[系统架构与底层技术全景 (.docs/ARCHITECTURE.md)](.docs/ARCHITECTURE.md)**：三层架构、内存地图、MC892 MMU 映射、全部核心子系统与 `LUT.S1P` 管线详述、双卡槽优先级。
- **[工程维护与排障手册 (.docs/MAINTENANCE.md)](.docs/MAINTENANCE.md)**：构建测试流程、不可逾越的实机安全铁律与自动门禁、全部固件 Hook 点台账、新插件开发模板、历次真机踩坑复盘与回滚指南。
- **[实机部署与操作指南 (.docs/USER_GUIDE.md)](.docs/USER_GUIDE.md)**：装卡目录、LUT 标签规范、按键/拨轮/触摸操作对照表与运行状态遥测解读。
- **[UI 视觉与控件规格 (.docs/lutista-ui-design-spec.md)](.docs/lutista-ui-design-spec.md)** 与 **[交互原型 (.docs/lutista-ui-prototype.html)](.docs/lutista-ui-prototype.html)**。

## 目录结构

```text
s1-mod-lutista+/
├── .docs/        # 架构文档、维护手册、使用指南、UI 定稿规格与原型
├── firmware/
│   ├── abi/      # Stage-1/SDK/FW-Syms/KV/Key/UI/FS/Heap/Style/Photo 单一真相源头文件
│   ├── core/     # S1_DK.BIN 核心运行时源码 (Zero-FPU)
│   ├── plugins/  # .S1P 卡内插件（LUT.S1P, BACKUP.S1P）
│   └── tests/    # x86 宿主单元测试（Core Foundation + LUT Stage-1/Stage-2）
├── out/sd_card/  # 构建导出的直接装卡部署包 + SHA256SUMS.txt
└── tools/        # ARMv7 交叉构建审计脚本、离线 .S1L 烘焙脚本与 QEMU 验收脚本
```

## 快速构建与验证

```bash
# 一键运行全部 x86 宿主测试 + ARM 交叉编译 + 安全门禁审计 + 导出 out/sd_card/
python3 -B tools/build_lutista.py

# GPU080 QEMU 端到端验收（默认复用 ../S1 的模拟器与测试盘，可通过 S1_DEVKIT_ROOT 覆盖）
python3 -B tools/verify_lutista_qemu.py
```
