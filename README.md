# Lutista+ (s1-mod-lutista+)

面向 **Panasonic Lumix DC-S1（MC892 / V2.40）** 的卡内 `.S1P` 插件运行时、光学仪器风格（Cine Rail）机身 UI 框架与创意调色/辅助插件生态。

## 架构概览

- **零重刷机内固件**：完全兼容已刷入 DC-S1 实机的加固版 Stage-1 引导底座（`S1___V24.bin`，`ABI 2.0`，256 KiB Stage-2 槽位 `0x00E00000..0x00E40000`）。
- **卡端核心运行时 (`S1_DK.BIN`)**：
  - `s1_hook`：4 字节对齐 SMP 原子动态链式 Thumb-2 Hook 引擎 + 硬件红线防火墙。
  - `s1_kv`：A/B 乒乓掉电容灾 KV 配置存储（`S1_UD_A.BIN` / `S1_UD_B.BIN`，`"S1KV"` + 单调 `generation` + IEEE CRC32，按插件命名空间隔离）。
  - `s1_key`：统一实体按键 / 拨轮 / 摇杆 / 屏幕状态服务，支持 Live View 长按 Fn 延迟判别（短按完整回注原厂）与面板打开时的零穿透拦截。
  - `s1_ui`：Lutista+ Cine Rail 菜单主面板（原生「设置 → 其他 → 在线使用手册」零 NAND 改写入口）+ Live View 两行式半透明快速浮窗（电影橙 `#FF6B2B` 主色 × 光谱青 `#2DD4BF` 点缀，复用原厂 DMP OpenVG 1.1 与机内 FDL 矢量字库）。

## 目录结构

```text
s1-mod-lutista+/
├── firmware/
│   ├── abi/      # Stage-1/Stage-2/FW-Syms/KV/Key/UI 单一真相源头文件
│   ├── core/     # S1_DK.BIN 核心运行时源码 (hook, kv, key, ui, core_main)
│   ├── plugins/  # .S1P 卡内插件（BACKUP.S1P 等）
│   └── tests/    # x86 宿主单元测试
└── tools/        # ARMv7 交叉构建脚本与 GPU080 QEMU 端到端验收脚本
```

## 常用命令

```bash
# 运行 x86 宿主单元测试（Hook + KV + Key + UI 状态机）
gcc -O2 -Wall -Wextra -Werror -DS1_HOST_TEST \
    -Ifirmware/abi -Ifirmware/core \
    firmware/tests/test_lutista_host.c -o /tmp/test_lutista_host && /tmp/test_lutista_host

# 构建卡端部署包（out/sd_card/：S1_DK.BIN + S1_PLUG.LST + *.S1P，无需密钥、无需重刷机内固件）
python3 -B tools/build_lutista.py

# GPU080 QEMU 端到端验收（默认复用 ../S1 的模拟器与测试盘，可通过 S1_DEVKIT_ROOT 覆盖）
python3 -B tools/verify_lutista_qemu.py
```
