# Lutista+ (`s1-mod-lutista-plus`)

面向 **Panasonic Lumix DC-S1（MC892 / V2.40）** 的卡端 `.S1P` 插件核心运行时、光学仪器风格（Cine Rail）机身原生 UI 框架、实时 3D-LUT 监看 / 直出 JPEG 烘焙与硬件功能解锁插件生态。

本项目作为 **[qh7574/lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit)**（Stage-1 引导底座、机内刷机门禁与 GPU080 QEMU 仿真平台）的上层卡端应用与插件实现仓库，所有功能迭代完全在存储卡端完成，**无需反复重刷机内 NAND**。

---

## 免责声明与非官方声明

- **与官方无关**：本项目为独立社区研究项目，**与松下株式会社（Panasonic Corporation / Panasonic Entertainment & Communication Co., Ltd.）及 Lumix 官方无任何关联、授权、赞助或背书关系**。文中提及的 Panasonic、Lumix、DC-S1 等商标与型号名称均归其各自权利人所有，仅用于技术兼容性描述。
- **仅供学习与研究**：本项目全部源码、文档与工具**仅供个人学习、逆向分析、嵌入式仿真与安全研究使用**。
- **不承担任何责任**：使用本项目（包括但不限于编译、模拟、加载卡内运行时/插件或任何形式的实机尝试）产生的一切直接或间接后果——包括设备变砖、校准数据损坏、存储卡数据丢失、保修失效、法律风险或其他损失——**均由使用者自行承担**，项目作者及贡献者不对任何行为和结果负责。
- **虚拟机与实体机边界**：QEMU 仿真通过**不等于**全部场景的实体相机安全（物理机 `uiTSK` 栈上限、真实存储卡 I/O 抖动、多核缓存一致性与供电掉电时序无法仅靠仿真穷尽验证）。
- **不含官方固件与密钥**：本仓库**不包含**任何松下官方固件镜像、专有二进制文件、字库文件或固件加解密密钥。

---

## 界面预览（QEMU LCD 1024×682 实录）

以下两张截图均在 [lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit) 提供的 GPU080 QEMU 仿真环境中直接运行真实 DC-S1 V2.40 固件 + `S1_DK.BIN` + `LUT.S1P` 捕获（复用原厂 DMP OpenVG 1.1 与机内 FDL 矢量字库）：

### 1. Cine Rail 机身主菜单面板
通过原厂菜单 **设置（扳手）→ 其他 → Lutista+ 设置**（加载 Lutista+ 后自动将原厂“在线使用手册”更名为 `Lutista+ 设置` / `Lutista+ Settings`）无痕进入，自动适配后背 LCD (`1024×682`) 与 OLED EVF (`1600×1200 @ 60fps` / `1600×600 @ 120fps` 等比预补偿)，支持方向键、控制拨盘、前后波轮及全屏蔽防穿透 LCD 触摸。

![Lutista+ Cine Rail 主菜单面板（QEMU LCD 1024×682）](assets/qemu_menu_lcd.png)

### 2. Live View 双行半透明快速浮窗
拍摄取景界面长按自定义快捷键（默认长按曝光补偿，短按无损回注原厂）即可呼出，采用前波轮切项 + 后波轮调值的双轴直达操控与 70 ms 防抖零阻塞异步切换；浮窗内触控交互，浮窗外 100% 透传原厂 Touch AF/AE。

![Lutista+ Live View 双行快速浮窗（QEMU LCD 1024×682）](assets/qemu_float_lcd.png)

### 3. `REMOTE` 伴侣网页端（自适应桌面 / 手机 PWA）
通过 `REMOTE.S1P` 启动纯内存 Linux HTTP 服务（`S1_WEB.ELF`，零改机内 rootfs / NAND），支持深浅色自适应主题、浏览器一键安装为独立 PWA 应用、远程同步控制全部 `.S1P` 插件参数（含网页端弹窗输入）、**5G Wi-Fi 实测 7.7 MB/s 高速导出 RAW / 4K MOV**、相册懒加载缩略图、流式零压缩 `.zip` 批量打包与 **EXIF/XMP 原地 1 字节无损星级读写**。

#### 桌面端（深色模式 · 相册与文件）
![Lutista+ Remote 桌面端相册视图（深色模式）](assets/web_desktop_gallery.png)

#### 移动端（深色控制面板 / 浅色多选相册与批量打星）
<table>
  <tr>
    <td align="center"><img src="assets/web_mobile_ctrl.png" alt="移动端深色控制面板" width="320"/><br/><sub>移动端 · 插件远程控制（深色）</sub></td>
    <td align="center"><img src="assets/web_mobile_gallery.png" alt="移动端浅色多选相册与打星" width="320"/><br/><sub>移动端 · 多选打包/逐个下载与批量打星（浅色）</sub></td>
  </tr>
</table>

---

## 核心特性

- **零重刷机内固件与无痕回滚**：向下兼容已刷入 DC-S1 实机的 Stage-1 引导底座（`S1___V24.bin`，`ABI 2.0`，256 KiB Stage-2 槽位 `0x00E00000..0x00E40000`）；内置 `dram_sleep` (`0x00384BC4`) 关机全量卸载钩子，支持开关机热唤醒与拔卡/删文件无痕回退纯原厂，**无需抠电池**。
- **卡端核心运行时 (`S1_DK.BIN`, ABI 2.5, Zero-FPU)**：
  - `s1_hook`：`%4 == 0` SMP 原子动态链式 Thumb-2 Hook 引擎（含 `07_postboot3` 代码域校验与双 16 位安全 Thumb-1 入口 Inline Hook）+ 单调跳板池 + 硬件红线防火墙。
  - `s1_sched` + `deinit`：核心统一 `uiTSK` 零 FPU 定时器/延迟任务调度器（单一核心持有 `0x002BD8AC` 心跳）与 LIFO 生命周期卸载注册表（`dram_sleep` 关机卸载或插件初始化失败回滚时自动清理）。
  - `s1_kv`：A/B 乒乓掉电容灾 KV 配置存储（`S1_UD_A.BIN` / `S1_UD_B.BIN`，`"S1KV"` + `generation` + IEEE CRC32）。
  - `s1_key` + Touch：实体按键 / 控制拨盘 / 前后波轮 / 摇杆服务、77.16 Hz 长按延迟判别（短按无损回注原厂）、原生虚拟快门安全注入（`key_set_virtual` / `key_is_phys_held`）与 `0x005F1654` 原生 LCD 触摸管线。
  - `s1_ui`：Cine Rail 菜单主面板 + Live View 双行半透明快速浮窗 + 零 FPU 取景 HUD 叠加层（`ui_register_lv_hud`，自动适配 LCD / EVF 60fps / EVF 120fps；支持零 Hook 内存覆写原厂入口名称为 `Lutista+ 设置`、多插件同快捷键自动合并浮窗、>2 项选项自动全屏列表页与 2 选 `<>` 快捷切换标识、18 项 OpenVG 状态完整保存恢复、中英双语自动跟随系统语言、显式 `\n` 双行与最低优先级 Toast、大小写切换 4×10 纯英文键盘、全屏锁定进度条，以及 **v2.5 通用远程 UI 树 JSON 反射与远程文本输入拦截**）。
  - `s1_photo` + `s1_heap` + `s1_fs` + `s1_style`：Still-DAG `0x110B` 原子超节点序列化、双通道 CDU JPEG 入口 Exact-Once 烘焙规划器（主图 + 照片网格缩略图独立无冲突通道，严格排除视频封面与回放）、3.06 MiB `07_postboot3` 回收大内存堆、双卡槽 exFAT/FAT32 + `LIST.TXT` 目录服务与照片格调安全联动（含 `L.新经典 / L.CLAS N`、`Like709`、`Like2100 HLG` 等全系格调）。
- **卡内插件 (`*.S1P`，默认加载顺序：`LUT → UNLOCK → TOOLS → REMOTE → BACKUP`)**：
  - `LUT.S1P`（Slot 0）：AVIO 硬件 9³ `0xBEEF` 乒乓实时监看（回放入口 `0x004BC3A4` 0ms 同步关断 + 回放/视频封面全链路零叠加）、双 LUT 叠加、自定义预设组、三层照片格调联动（含 `L.新经典 (L.CLAS N)`）、**3-Core ThreadX SMP + NEON 17³/33³ 照片直出与回放网格缩略图同步烘焙**（Cached Pool 3 `flags=0x0400` + 2×2 Bayer 防断层抖动，开启开关自动弹出最低优先级「仅支持照片直出 / 视频为仅预览」提示）、基于 `s1_sched` 的 70 ms 防抖零阻塞切换、机内异步批量缓存生成与 PC 离线 `.S1L` 预烘焙。
  - `UNLOCK.S1P`（Slot 1, Zero-FPU）：**视频录制时长解锁**（`07_postboot3` 三处 `%4 == 0` 原子字，移除 15 分钟与 29 分 59 秒上限并完整保留原厂过热/低电/满卡保护，纯 RTOS 三字录像空闲门禁，关机自动还原）+ **视频规格解锁子页面**（`ALL-I 10-bit 全家桶` 含 25p/50p/30p/60p 并已剔除乱码不可用项与同步 PB1 界面标签、**`3K Open Gate (2880×1920 3:2 59.94p/50.00p 10-bit HEVC)`** 全画幅 2×2 Binning 复用 MOV C4K 60p/50p 槽位、`HEVC 码率上限` 250M/265M 嵌套选择与孤立 QID 自动自愈）+ **Slot 2 (`B:`) SD 卡 Linux `dfs` 实时状态诊断与总线修复**（默认开启回放 UHS-I 防误重挂修复，消除 ~600 ms LV→PB 卡顿，并提供实验性 Wi-Fi 保持 UHS-II 开关）；菜单页签跨语言统一显示 `UNLOCK`。
  - `TOOLS.S1P`（Slot 2, Zero-FPU）：实用小工具合集插件（页签 `TOOLS`）。包含：
    - **关机机械快门帘保护**（关 / 仅下一次关机 / 每次关机，默认关闭）：基于原厂两段式 MSHUT 驱动与本机实时 EEPROM 校准参数在物理开关关机时自动闭合快门帘防尘、下次开机原厂自检自动复位，内置 8 处固件指纹、电量/AC-DC、录像空闲、光电开关极性校验与 600 ms 硬超时断电保护；
    - **MF 陷阱对焦（Trap Focus）**：复用原厂 MF 半按快门（激活防抖态）待命、完全松开即解除、手动全按零延迟优先；仅在单拍 / 连拍 I / 连拍 II 且有效 MF 拍照取景态生效；基于 ISP 线性亮度流（`L4 432×288`）实现去面积偏置的 Top-K 单调边缘陡峭度（MTF）算法，提供 **峰值触发 / 闯入触发** 双模式、**5 档内置 + 最多 16 组可命名自定义灵敏度预设**（全屏键盘输入、KV 持久化）以及跟随原厂对焦框位置与大小的实时清晰度指示条；快速浮窗自动合并至同一长按快捷键末尾（含`关机快门帘`、`陷阱对焦`、`对焦阈值`、`焦点指示器`）。
  - `REMOTE.S1P`（Slot 3, Zero-FPU）+ `S1_WEB.ELF`（ARMv7 静态 Linux 服务）：**纯内存零改 rootfs 的机内 Wi-Fi 伴侣与高速文件传输服务**（页签 `REMOTE`，支持合并浮窗与双行连接/关闭 Toast 通知；**使用前需在相机原厂菜单开启蓝牙功能以保持 MT6630 驱动常驻，无需配对手机**）。开机 100% 只读，按需开启 **相机 2.4G AP（实测 3.4 MB/s）** 或 **连接外部 5G 热点（实测 7.7 MB/s，打满 MT6630 物理上限）**，内置自适应深浅色离线 PWA 网页（Gzip 压缩嵌入），支持全插件远程控制与网页端重命名弹窗、LUT 一键上传自动 8.3 + `LIST.TXT` + 远程扫描/建缓存、相册缩略图自动去黑边、灯箱左右滑动切图与视频在线播放、**多选流式零压缩 `.zip` 打包 / 逐个下载**，以及 **EXIF/XMP 星级实时识别与原地 1 字节无损单张/批量打星**。
  - `BACKUP.S1P`（Slot 4, Zero-FPU）：原厂只读加密/校准数据安全备份插件。

---

## 文档导航与使用说明

项目根目录提供了四份分工明确的工程文档，请按角色与场景查阅：

| 文档 | 面向读者 | 内容与使用时机 |
| :--- | :--- | :--- |
| **[`Deployment_Guide.md`](Deployment_Guide.md)**<br/>用户部署指南 | **首次装机 / 升级用户** | 首次部署与日常升级全流程：确认 NAND Stage-1 底座状态、原厂 V2.40 首次服务模式跳签与底座刷写、准备启动卡、机内备份核验、日常换卡升级与异常回退排查。 |
| **[`USER_GUIDE.md`](USER_GUIDE.md)**<br/>实机部署与操作指南 | **实机用户** | 日常拍摄与插件操作手册：存储卡目录与 `LIST.TXT` 规范、机内建缓存 vs PC 离线 `.S1L` 对比、照片格调自动识别标签、**按键 / 拨轮 / 触摸完整对照表**、`LUT` 遥测字段解读、**`UNLOCK` 视频不限时 / 视频规格解锁与 SD 总线修复说明**及纯原厂回滚步骤。 |
| **[`ARCHITECTURE.md`](ARCHITECTURE.md)**<br/>系统架构与底层技术全景 | **开发者 / 逆向研究者** | 深入理解内部实现时查阅：三层解耦架构图、开机探测与 `dram_sleep` 卸载生命周期、`03_program` 尾部 RWX 内存布局与 `07_postboot3` 3.06 MiB 堆回收、MC892 DMA→CPU VA MMU 映射表、七大核心子系统（Hook/KV/按键触摸/OpenVG UI & EVF 120fps/Still-DAG/`s1_sched`）、`LUT.S1P` 与 `UNLOCK.S1P`（含 DC-S1 Linux `dfs`/`sdd.ko` 双核存储边界）。 |
| **[`MAINTENANCE.md`](MAINTENANCE.md)**<br/>工程维护、开发规范与排障手册 | **项目维护者 / 插件作者** | 修改代码、新增 `.S1P` 插件或排查实机异常时必读：依赖工具链与构建/栈深审计命令、**编译期自动门禁与运行时安全红线**（Zero-FPU / Zero-ARM-BLX / `.su <= 1024 B` / `%4==0` Hook）、DC-S1 V2.40 全量固件 Hook 与原子补丁台账、新插件最小开发骨架、历次真机踩坑根因复盘及装卡 SHA-256 核验流程。 |
| **[`deploy-lutista-plus`](.agents/skills/deploy-lutista-plus/SKILL.md)**<br/>AI Agent 实机部署 Skill | **AI Coding Agent / 自助装机用户** | 拉取仓库后可直接让支持 `SKILL.md` 的 Agent 按步骤引导部署：覆盖 Phase 1 NAND 底座确认/刷写、Phase 2 存储卡 8 文件部署、原厂蓝牙前置检查、回滚排障，并内置零依赖校验脚本（`verify_sd_card.py`、`verify_backup.py`）。 |

### 使用内置 AI Agent 部署 Skill

仓库内置了面向 Windows（PowerShell + WSL2）的实机部署 Skill：[`.agents/skills/deploy-lutista-plus/SKILL.md`](.agents/skills/deploy-lutista-plus/SKILL.md)。拉取仓库后，支持 `.agents/skills/` 自动发现的 Agent 可直接加载该 Skill，按交互式检查清单引导完成：

- **Phase 1（NAND 底座）**：核对机身型号与 V2.40 版本、检查是否已刷入 Stage-1 ABI 2.0 底座、服务模式临时解锁与安全红线提醒（参考 [phase1-nand-base.md](.agents/skills/deploy-lutista-plus/references/phase1-nand-base.md)）；
- **Phase 2（存储卡端）**：8 文件卡根目录部署、`S1_BAK.BIN` 备份校验、`LUT\LIST.TXT` 配置、`REMOTE` 原厂蓝牙开启提示及日常换卡升级（参考 [phase2-sd-card.md](.agents/skills/deploy-lutista-plus/references/phase2-sd-card.md)）；
- **排障与回退**：常见故障对照、双卡优先级与拔卡冷启动回退纯原厂（参考 [troubleshooting.md](.agents/skills/deploy-lutista-plus/references/troubleshooting.md)）。

也可以直接手动运行随 Skill 附带的两个零依赖 Python 校验脚本：

```powershell
# 核对存储卡根目录 8 个核心文件与 SHA256SUMS.txt（将 F:\ 改为实际卡盘符）
python .agents\skills\deploy-lutista-plus\scripts\verify_sd_card.py F:\

# 只读校验本机导出的 512 KiB EEPROM 备份 S1_BAK.BIN（S1BK v2 + CRC32 + SHA-256）
python .agents\skills\deploy-lutista-plus\scripts\verify_backup.py F:\S1_BAK.BIN
```

---

## 前置依赖与底层底座（`lumix-s1-devkit`）

本仓库负责卡端 Stage-2 核心与 `.S1P` 插件生态，底层启动与仿真验收依赖配套仓库：

- **[qh7574/lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit)**
  - 提供一次性刷入实体机 NAND 的 **Stage-1 卡启动引导器**（`S1___V24.bin`，ABI 2.0）与机内 **Safe-Gate 硬门禁**；
  - 提供原厂 V2.40 服务模式首次跳签工具（`s1-tools/service-unlock/`）；
  - 提供 **GPU080 QEMU 全系统仿真器**与**拟物实时网页控制台**，供本仓库执行无真机风险的端到端 UI/交互验收（`tools/verify_lutista_qemu.py`）。

---

## 快速构建、离线 `.S1L` 生成与验证

### 环境要求
- Linux（Ubuntu 24.04 / WSL2）
- `gcc`（x86_64 宿主单测）+ `arm-none-eabi-gcc` 工具链（交叉编译与反汇编安全审计）
- Python 3.10+（零第三方依赖）

### 1. 一键编译、宿主单测与安全门禁审计

```bash
# 运行全部 x86 宿主单测（Core + LUT + UNLOCK + TOOLS）-> ARMv7 交叉编译 -> Zero-FPU/Zero-ARM-BLX/栈深<=1024B 审计 -> 导出 out/sd_card/
python3 -B tools/build_lutista.py
```

构建通过后，`out/sd_card/` 会生成可直接拷入存储卡根目录的部署包及 `SHA256SUMS.txt`：
- `S1_DK.BIN`、`S1_PLUG.LST`、`LUT.S1P`、`UNLOCK.S1P`、`TOOLS.S1P`、`REMOTE.S1P`、`BACKUP.S1P`、`S1_WEB.ELF`、`SHA256SUMS.txt`

### 2. PC 端离线 `.S1L` 生成脚本 (`tools/bake_s1l.py`)

除了将原生 `.cube` / `.cub` 拷入存储卡 `LUT\` 后在机内点击「生成高速缓存」外，还可以直接在电脑上运行 [`tools/bake_s1l.py`](tools/bake_s1l.py) 将 `.cube` 预烘焙为即插即用的 `S1L1` 二进制包（内置 64B 头部 + IEEE CRC32 + AVIO 9³ `0xBEEF` 硬件预览表 + 17³ 或 33³ Direct-YCbCr 直出表 + 可选照片格调标签），直接放入存储卡 `LUT\` 目录即可**零等待、免机内建缓存**加载：

```bash
# 1. 查看全部参数说明
python3 -B tools/bake_s1l.py --help

# 2. 将单个 .cube 预烘焙为 17^3（高速）或 33^3（精细）的 .S1L 文件，并可选覆写标题与目标照片格调
python3 -B tools/bake_s1l.py \
  --in  ./Kodak2383.cube \
  --out ./out_luts/KODAK23.S1L \
  --grid 33 \
  --title "Kodak 2383 Warm" \
  --style VLOG

# 3. 批量转换整个目录的 .cube 文件（示例：17^3 默认精度，自动继承文件内 #LUMIXPHOTOSTYLE 标签）
mkdir -p ./out_s1l
for f in ./my_cubes/*.cube; do
  base="$(basename "${f%.*}")"
  python3 -B tools/bake_s1l.py --in "$f" --out "./out_s1l/${base}.S1L" --grid 17
done

# 4. 生成一套内置示例 LUT（含 1 个原生 .CUB 与 2 个预烘焙 .S1L，方便快速体验或 QEMU 验证）
python3 -B tools/bake_s1l.py --samples-dir ./sample_luts
```

- `--grid` 支持 `17`（默认，约 23 KiB，L1 缓存命中极佳）或 `33`（约 147 KiB，精细梯度）。
- `--style` 支持的格调标签（同时兼容 `.cube` 首部 `#LUMIXPHOTOSTYLE <TAG>`）：`STD`、`VIVD`、`NAT`、`FLAT`、`LAND`、`PORT`、`MONO`、`LMONO`、`LMONOD`、`CNED`/`CNED2`、`CNEV`/`CNEV2`、`709L`、`VLOG`/`V-LOG`、`HLG`/`2100HLG`。

#### LUT 文件格式与 `LIST.TXT` 清单（必读）

- **支持格式**：`.CUBE` / `.CUB`（Adobe 3D LUT，`LUT_3D_SIZE` 9/17/33/65）、`.VLT`（松下 12-bit LUT）、`.S1L` / `.S5L`（预烘焙二进制高速包，免机内建缓存即插即用）。单卡目录最多合计收录 **128 个**（`A:` 与 `B:` 合并去重，`A:` 优先）。
- **为什么需要 `LUT\LIST.TXT`**：DC-S1 的 Linux 文件系统服务（`dfs` `cmd 26`）在目录枚举时硬编码了 **8.3 短文件名过滤**（总长 `≤12`、主名 `≤8`、扩展名 `≤3`），会自动忽略 **`.cube`（4 位扩展名）**、长文件名及含空格/中文的文件名；但底层 `vfs_open64` 原生支持完整长文件名与 `.cube`。在 `LUT\` 下放置 **`LIST.TXT`** 即可绕过目录枚举限制，让所有长名/中文/`.cube` 文件正常显示并加载（若全部改为 8.3 短名如 `KODAK23.S1L`、`CINE1.CUB` 则无需 `LIST.TXT`）。
- **`LIST.TXT` 格式示例**（UTF-8，每行一条，支持 `#` 注释与 `|自定义显示名`）：
  ```text
  # 每行写一个完整文件名，可选用 | 指定机内显示名称（最多约 10 个汉字）
  Kodak 2383 Warm.cube|柯达2383
  Fuji Eterna Vlog.cube|富士电影感
  KODAK23.S1L
  ```
- 完整装卡布局、双卡槽规则与机内操作说明请参见 [`USER_GUIDE.md`](USER_GUIDE.md)。

### 3. GPU080 QEMU 端到端 UI 验收（可选）

若本地已克隆并构建 [qh7574/lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit)（默认查找并列目录 `../S1`，可通过环境变量 `S1_DEVKIT_ROOT` 指定路径）：

```bash
S1_DEVKIT_ROOT=/path/to/lumix-s1-devkit python3 -B tools/verify_lutista_qemu.py
```

验收完成后会在 `out/` 生成实测 LCD 截图（`qemu_menu_lcd.png`、`qemu_float_lcd.png`、`qemu_picker_lcd.png`、`qemu_cache_progress_lcd.png`）。

---

## 目录结构

```text
s1-mod-lutista-plus/
├── README.md            # 项目总览、文档导航、构建与离线 .S1L 工具说明
├── Deployment_Guide.md  # 首次部署、Stage-1 底座刷写、启动卡准备、日常更新与回退排查指南
├── USER_GUIDE.md        # 实机部署、装卡结构、按键/拨轮/触摸操作对照与遥测解读
├── ARCHITECTURE.md      # 系统分层架构、内存与 MMU 映射、核心子系统与 LUT 管线全景
├── MAINTENANCE.md       # 维护规范、安全门禁红线、全量 Hook 台账、新插件模板与排障库
├── LICENSE            # GNU General Public License v2.0 or later (GPL-2.0-or-later)
├── assets/            # README 嵌入的 QEMU LCD 实录截图与伴侣网页端截图
├── .agents/
│   └── skills/
│       └── deploy-lutista-plus/  # AI Agent 实机部署 Skill（SKILL.md + references/ + scripts/）
├── firmware/
│   ├── abi/           # Stage-1/SDK/FW-Syms/KV/Key/UI/FS/Heap/Style/Photo/Sched/LinuxBridge 头文件
│   ├── core/          # S1_DK.BIN 核心运行时源码 (100% Zero-FPU)
│   ├── linux/         # 纯内存 Linux 引导桩 (s1_kstub.c)、HTTP 伴侣服务 (s1_web.c) 与 Web UI (web/index.html)
│   ├── plugins/       # .S1P 卡内插件源码（LUT, UNLOCK, TOOLS, REMOTE, BACKUP, DEMO）
│   └── tests/         # x86 宿主单元测试（Core Foundation + LUT + UNLOCK + TOOLS）
├── tools/
│   ├── build_lutista.py       # x86 单测 + ARM 交叉编译 + Web UI Gzip/PNG 打包 + 安全审计 + SD 包导出
│   ├── bake_s1l.py            # PC 端 .cube -> .S1L 离线预烘焙与示例生成脚本
│   ├── dev_web_preview.py     # PC 本地 Web UI Mock 预览服务器 (http://127.0.0.1:18080/)
│   └── verify_lutista_qemu.py # GPU080 QEMU 端到端 UI/交互验收脚本
└── out/sd_card/       # [本地构建产物, gitignored] 直接装卡部署包 + SHA256SUMS.txt
```

---

## 致谢（Acknowledgments）

本项目的底层卡引导底座、仿真验证、实时 3D-LUT 管线与插件化框架受益于以下优秀开源与社区项目，谨此致谢：

- **[qh7574/lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit)** — 本项目的底层 Stage-1 卡启动引导底座、机内 Safe-Gate 刷机门禁、GPU080 QEMU 全系统模拟器与拟物实时网页控制台。
- **[LumiMod/Luminol](https://github.com/LumiMod/Luminol)** — Lumix 卡端自定义固件、实时 3D-LUT 监看/直出与插件生态的先驱设计与核心灵感来源。
- **[CraneBW/lumix-s1-mod](https://github.com/CraneBW/lumix-s1-mod)** — 同代 Panasonic Lumix DC-S1 固件修改与底层研究社区参考项目。
- **[LumiMod/s5-emulator](https://github.com/LumiMod/s5-emulator)**、[LumiMod/Lumix_Tool](https://github.com/LumiMod/Lumix_Tool) 与 **[LumiMod/lumix-s5-v29-firmware](https://github.com/LumiMod/lumix-s5-v29-firmware)** — 同代松下平台硬件建模、固件格式与逆向工程研究参考。
- **[QEMU](https://www.qemu.org/)** — 强大的开源处理器与全系统仿真底座。

---

## 许可证（License）

本仓库采用 **GNU General Public License v2.0 or later（GPL-2.0-or-later）** 许可协议（与底层底座 [lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit) 保持完全一致），详见根目录 [LICENSE](LICENSE)。

---

## 赞助支持

如果我的项目对你有帮助，可以考虑一点小小的鼓励✨

<table>
  <tr>
    <td align="center"><img src="assets/sponsor_alipay.png" alt="支付宝收款码" width="220"/></td>
    <td align="center"><img src="assets/sponsor_wechat.png" alt="微信收款码" width="220"/></td>
  </tr>
</table>
