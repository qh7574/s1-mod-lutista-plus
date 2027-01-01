# Lutista+ 系统架构与底层技术全景文档

> 适用目标：**Panasonic Lumix DC-S1（MC892 / V2.40）**  
> SDK ABI 版本：**v2.5**（向下兼容已刷入机内 NAND 的 Stage-1 ABI 2.0 引导底座 `S1___V24.bin`，由 [lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit) 构建）  
> 相关文档：[项目总览 (README.md)](README.md) · [实机部署与操作指南 (USER_GUIDE.md)](USER_GUIDE.md) · [工程维护与排障手册 (MAINTENANCE.md)](MAINTENANCE.md)

本文档详述 `s1-mod-lutista+` 的分层架构、内存与 MMU 映射、核心运行时子系统（含 `s1_sched` 统一调度器、v2.4 虚拟快门注入/Live View HUD 叠加层、v2.5 远程 UI 反射/文本输入拦截与 EVF 60/120fps 渲染适配）、`LUT.S1P`、`UNLOCK.S1P`、`TOOLS.S1P`、`REMOTE.S1P` + `S1_WEB.ELF` 纯内存 RTOS↔Linux 桥接架构、`ASTRO.S1P` IBIS 传感器位移赤道仪、电源热唤醒生命周期及双卡槽优先级规则，供后续开发者与维护者查阅。

---

## 1. 总体分层架构

项目采用「**机内极简引导底座 + 卡端核心运行时 + 卡端独立插件**」三层解耦架构：机内 NAND 仅需一次性刷入经过静态门禁验证的 Stage-1 引导器（`S1___V24.bin`），此后所有核心功能升级、UI 迭代与新插件开发**完全在存储卡端完成，零重刷 NAND**。

```mermaid
flowchart TD
    NAND["机内 NAND (03_program.bin)<br/>Stage-1 引导底座 @ 0x00DFA000<br/>Safe-Gate @ 0x00DF8000"]
    STAGE2["卡端 Stage-2 核心 (S1_DK.BIN)<br/>加载至 0x00E00000 (256 KiB RWX)"]
    PLUGS["卡端插件生态 (.S1P)<br/>Arena 0x00E50000..0x00F50000 (16 × 64 KiB)"]
    LUT["LUT.S1P (Slot 0 @ 0x00E50000)<br/>AVIO 9³ 实时预览 + 3C SMP 17³/33³ JPEG 烘焙"]
    UNL["UNLOCK.S1P (Slot 1 @ 0x00E60000)<br/>视频录制不限时 / 规格解锁 + Slot 2 SD 总线修复"]
    TLS["TOOLS.S1P (Slot 2 @ 0x00E70000)<br/>关机机械快门帘保护 + MF 陷阱对焦"]
    REM["REMOTE.S1P (Slot 3 @ 0x00E80000)<br/>纯内存 Linux 伴侣桥接 + S1_WEB.ELF"]
    AST["ASTRO.S1P (Slot 5 @ 0x00EA0000)<br/>零手机双帧校准 + 三轴 IBIS 对称预偏移赤道仪"]
    BAK["BACKUP.S1P (Slot 4 @ 0x00E90000)<br/>原厂只读加密/数据安全备份"]
    SKN["UI_STOCK.S1P (Slot 6 @ 0x00EB0000, 可选)<br/>仿原厂 MC892 风格 UI 皮肤与 LUT 快捷条"]
    SLEEP["dram_sleep 电源卸载钩子<br/>0x00384BC4 (%4==0 BL 0x0038730C)"]

    NAND -->|"开机探测 A: -> B:<br/>CRC32 + SHA-256 双校验"| STAGE2
    STAGE2 -->|"读取 S1_PLUG.LST<br/>按 Slot 隔离加载"| PLUGS
    PLUGS --> LUT
    PLUGS --> UNL
    PLUGS --> TLS
    PLUGS --> REM
    PLUGS --> AST
    PLUGS --> BAK
    PLUGS -.-> SKN
    STAGE2 -->|"关机/待机前 LIFO 执行 deinit<br/>并原子还原全部 Hook、清空 env->loaded"| SLEEP
    SLEEP -.->|"下次开机热唤醒重新探测加载<br/>拔卡自动回退纯原厂"| NAND
```

### 1.1 启动与卸载生命周期

1. **Stage-1 触发**：`uiTSK` 启动后通过原厂按键分发点（`0x00403D68` / `0x00404506`）唤醒 Stage-1 引导器（`0x00DFA000`）。
2. **卡槽探测与安全回退**：确认 `STORAGE_RPC_READY`（`0x026D1770`）就绪后，按 **Slot 1 (`A:`, CFexpress) → Slot 2 (`B:`, SD)** 顺序查找 `S1_DK.BIN`。若两张卡均无 `S1_DK.BIN` 或连续失败达到 BootGuard 上限（2 次），则直接静默回退纯原厂固件。
3. **双完整性校验**：Stage-1 使用 15 KiB DMA 弹跳缓冲（`0x00DFC400`）读入 64 字节 `S1DevKitHeader`（`"S1DK"`）与负载，强制校验 **IEEE CRC32 + FIPS 180-4 SHA-256**，清零 `.bss` 并执行 SMP 指令缓存同步（`icache_sync_smp`）后跳转 `s1_core_main(env)`。
4. **核心初始化 (`s1_core_main`)**：依次初始化 `s1_hook` → `s1_deinit` → `s1_sched` → `s1_heap` → `s1_kv` → `s1_key` → `s1_ui_mgr` → `s1_ui_render` → `s1_photo`，组装 `S1SdkApi`（v2.3）表，按同卡槽 `S1_PLUG.LST` 逐一加载并初始化 `.S1P` 插件，最后安装 `dram_sleep` 电源卸载钩子（`0x00384BC4`）。
5. **插件失败隔离**：任意插件 `plugin_init()` 返回非 0 时，`s1_core_main` 立即按 `owner_slot` 依次执行 `s1_deinit_run_owner(..., S1_DEINIT_ROLLBACK)` → `s1_sched_remove_owner()` → `s1_hook_remove_owner()` → `s1_key_remove_owner()` → `s1_photo_remove_owner()` 自动回滚，不影响其他插件与机身稳定性。
6. **热关机/休眠完整卸载 (`hook_dram_sleep_teardown`)**：DC-S1 拨动电源开关关机进入 LPDDR4 自刷新（`dram_sleep`, `0x00384BAA`）时，`0x00130000..0x00F50000` 会残留在 DRAM 中，而下次开机 `crt0` 会清空原厂 `.bss`、重建 ThreadX TCB 表与内存池并重载 `05_postboot1`/`07_postboot3`。通过在 `0x00384BC4` 挂钩并按序执行 `s1_deinit_run_all(S1_DEINIT_POWER_OFF)`（允许插件先还原代码补丁等资源）→ `s1_sched_shutdown()` → `s1_photo_shutdown()` → `s1_hook_remove_all()` + 清零 `g_boot_env->loaded` 与 `S1CoreState.magic`，保证每次开关机/换卡均执行全新、干净的重载，**无需抠电池**。

---

## 2. 内存空间与 MMU 映射

### 2.1 `03_program.bin` 尾部 RWX 空洞布局 (`0x00DF6000..0x00F50000`)

所有地址由 `firmware/abi/s1_stage1_abi.h` 与 `firmware/abi/s1_sdk_abi.h` 的 `_Static_assert` 在编译期强制防重叠校验：

| 地址区间 | 大小 | 归属 | 说明 |
| :--- | ---: | :--- | :--- |
| `0x00130000..0x00DF5FFF` | ~12.8 MiB | 原厂 `03_program.bin` | 主固件代码、只读常量与部分数据 |
| `0x00DF8000..0x00DF9FFF` | 8 KiB | NAND Safe-Gate | 机内刷机硬门禁（只读红线保护） |
| `0x00DFA000..0x00DFBFFF` | 8 KiB | NAND Stage-1 | 最小卡引导器（只读红线保护） |
| `0x00DFC000..0x00DFC3FF` | 1 KiB | Stage-1 Env/Lock/BootGuard | `S1BootstrapEnv` (`0x00DFC000`), Lock (`+0x100`), BootGuard (`+0x140`) |
| `0x00DFC400..0x00DFFFFF` | 15 KiB | Stage-1 DMA 弹跳缓冲 | 64B 对齐，与 `VFS_READ64` 交互 |
| `0x00E00000..0x00E3FFFF` | **256 KiB** | **Stage-2 Core (`S1_DK.BIN`)** | 当前约 45.9 KiB payload (`47,048 B`) + 62.4 KiB `.bss` (`63,848 B`) = 108.2 KiB（余量 ~148 KiB） |
| `0x00E41000..0x00E41FFF` | 4 KiB | `S1CoreState` | 核心遥测、16 槽位状态与 1 KiB 环形日志 |
| `0x00E42000..0x00E43FFF` | 8 KiB | Dynamic Trampoline Pool | 256 × 32 B 单调递增跳板池（永不复用，杜绝跨核 UAF） |
| `0x00E50000..0x00F4FFFF` | **1,024 KiB** | **Plugin Arena (16 × 64 KiB)** | Slot 0 = `LUT.S1P` (`0x00E50000`)；Slot 1 = `UNLOCK.S1P` (`0x00E60000`)；Slot 2 = `TOOLS.S1P` (`0x00E70000`)；Slot 3 = `REMOTE.S1P` (`0x00E80000`)；Slot 4 = `BACKUP.S1P` (`0x00E90000`)；Slot 5 = `ASTRO.S1P` (`0x00EA0000`)；Slot 6 = `UI_STOCK.S1P` (`0x00EB0000`，可选皮肤，默认注释关闭) |
| `0x00F50000..0x013CFFFF` | ~4.5 MiB | 原厂 `05_postboot1.bin` | OpenVG/EGL UI、FDL 字库、触摸映射（需检查 `*[0x00F50000] == "LOAD"`） |
| `0x013F0000..0x018AFFFF` | ~4.75 MiB | 原厂 `07_postboot3.bin` | `.text/.rodata` 止于 `0x01890304`，其后原为 `.data` LMA |
| `0x018B0000..0x01BBFFFF` | **3.06 MiB** | **`s1_heap` 回收大内存池** | `07_postboot3` `.data` 拷贝至 `0x049E2000` 后回收的连续 RW RAM（需校验 `*[0x049E200C] == 0x80801000`） |

### 2.2 MC892 静态 MMU 物理/DMA → CPU VA 映射 (`s1_photo.c`)

已由 `02_loader3.bin` (`0x0E74..0x11A4`)、`03_program.bin` (`0x00D18358` 转换函数) 及内存池定义（`0x00295D50`）交叉验证：

| DMA / 输入地址段 | CPU VA 转换规则 | 缓存属性 | 典型用途 |
| :--- | :--- | :--- | :--- |
| `0x82000000..0x960FFFFF` | `va = dma - 0x80000000` | **Cached (Bank 0)** | RTOS 常规缓存图像缓冲（烘焙前后需 `DCCIMVAC` / `DCCMVAC`） |
| `0x96100000..0xEFFFFFFF` | `va = dma - 0x80000000` | Uncached (Bank 0) | 非缓存图像缓冲 |
| `0x02000000..0x7FFFFFFF` | `va = dma + 0x80000000` | Uncached (Bank 1) | Pool `0x2C` 主图 YUV（覆盖顶部 `0x70000000..0x7FFFFFFF` → `0xF0000000..0xFFFFFFFF`） |
| `0xF0000000..0xFFFFFFFF` | `va = dma`（恒等） | Uncached (Bank 1 High VA) | Pool `0x04` 等高段 CPU VA 缓冲 |

> **关键细节**：光学畸变/过扫描裁剪会在主图 YUV 起始地址叠加偶数偏移（如 `+0x02`、`+0x10`），因此地址检查强制要求 2 字节对齐（拒绝奇数），且严禁跨 Bank 边界或落入低段 OS RAM (`< 0x02000000`)。

---

## 3. 核心运行时子系统 (`firmware/core/`)

### 3.1 动态 Hook 引擎 (`s1_hook.c`)

- **SMP 原子写入**：严格要求目标地址 `% 4 == 0`（拒绝 `% 4 == 2` 并返回 `S1_HOOK_ERR_UNALIGNED`），仅执行单条 32 位 `STR` 原子改写指令，配合关中断 + 自旋锁 + `DMB/DSB` + `icache_sync_smp`。
- **双模式挂钩**：
  - `s1_hook_bl(callsite, replacement, ...)`：验证原指令为 Thumb-2 32 位 `BL`，通过单调跳板池支持多插件链式挂载（LIFO/FIFO 链表 + `next_fn_slot`）。
  - `s1_hook_inline(func_addr, replacement, ...)`：验证函数入口为安全的 4 字节 Thumb-2 指令（如 `stmdb sp!, ...`）或 `% 4 == 0` 的双 16 位重定位安全 Thumb-1 序言（`thumb16_is_reloc_safe`，如 `push {r4-r6, lr}; mov r4, r1`，严格排除 PC 相对寻址与分支指令），并生成无冲突跳板。
- **硬件红线防火墙 (`addr_is_protected`)**：禁止 Hook 中断向量、EEPROM 实时镜像（`0x00150000..0x001D0000`）、刷机/Channel-4 升级路径、Safe-Gate、SHA-256 引擎、GIC/IRQ 与 Stage-1 自身入口。对 `05_postboot1.bin` 区间仅在 `0x00F50000 == "LOAD"` 时放行；对 `07_postboot3.bin` 代码区（`0x013F0020..0x01890300`）双校验 `0x013F0000 == "LOAD"` 且 `0x049E200C == 0x80801000`（`.data` 迁出完成），并严格避开 `0x018B0000+` 大内存堆区。

### 3.2 掉电容灾 KV 存储 (`s1_kv.c`)

- 采用 **A/B 乒乓文件**（`S1_UD_A.BIN` / `S1_UD_B.BIN`，位于 Stage-1 启动卡根目录）。
- 24 字节小端文件头：`magic="S1KV"` + `version=1` + `mod_count` + 单调递增 `generation` + `payload_len` + `payload_crc32` + `header_crc32`。
- 开机同时校验 A/B 两份，选取校验通过且 `generation` 更高的一份；写盘时仅覆写旧槽位，断电时另一槽位保证 100% 可回退。
- 按插件文件名隔离命名空间，支持 `i32`/`u32`/`str`/`blob`；**严禁在渲染线程落盘**，仅在关闭 UI 或主动保存时同步 `s1_kv_flush()`。

### 3.3 实体按键、长按判别与 LCD 触摸管线 (`s1_key.c` + `s1_ui_mgr.c`)

- **双流按键劫持**：挂钩 `KEY_FILTER_A`（`0x00403C8C`, 真实硬件按键流 `is_hw_stream=1`）与 `KEY_FILTER_B`（`0x004044F4`, 脚本/单键注入流 `is_hw_stream=0`），均在所有下游按钮/拨轮/快门分发前运行于 `uiTSK` 线程。
- **长按延迟判别与短按无损回注**：
  - 仅在某按键被启用浮窗的插件绑定且当前处于 `LIVEVIEW` 时，按下上升沿暂吞 `trig/held`；
  - 若持续按住 `>= 520 ms`（DC-S1 实测 `0x026D6E2C` 时钟为 **77.16 Hz ≈ 12.96 ms/tick**，40 ticks ≈ 0.52s），触发 `EV_LONG_PRESS` 打开浮窗；
  - 若提前松开，向原厂 `pkt[]` 合成回注 1 tick `trig`，完整保留原厂短按 Fn 功能。
- **硬件开关位保护**：`clear_all_in_pkt()` 严格使用精确用户按键掩码（`B0=0x0FF86FFF` 含控制拨盘 `0x0C000000`, `B1=0x0000400F`, `B2=0x0000001F`），**绝不清除**未映射的电源开关拨杆、模式拨盘、驱动拨盘、AF/MF 拨杆与卡门开关位。
- **LCD 触摸管线 (`0x005F1654`)**：
  - 硬件 Cypress TrueTouch I2C2 (`0x0057A948` `TPL_PollTouch`) 将 22 字节触摸包经 `msg 0x00124410` 投递至 `uiTSK` 唯一入口 `0x005F1642`，先 `memcpy` 到 `0x0291C6E0` (`S1FwTouchPkt`)，随后在 `%4 == 0` 的 `0x005F1654` 调用 `free_msg_buf(0x005D5EA8)`。
  - 核心挂钩 `0x005F1654`（运行在 `uiTSK` 单线程，与 UI 状态机零竞态），先释放消息缓冲防止池泄漏，再将原厂 `640×480` 顶左坐标线性映射为活跃视口坐标（`vx = x1 * vp_w / 640`, `vy = y1 * vp_h / 480`，与原厂 `0x00F6ED64` 比例系数 `1.60` / `1.4208333` 完全一致，纯整数零 FPU）：
    - **主菜单 / 进度条锁定模态**：支持完整点击/滑块拖动/列表滑动，**100% 消费触摸并清零 `state1/state2/flags` 与原厂 `0x026D5A88+0x0C/0x14` 标志**，彻底杜绝穿透到底层原厂菜单（同步在 `s1_key.c` 空闲包清空 `pkt[19..20]`）。
    - **Live View 双行浮窗**：点在浮窗矩形内由浮窗交互并消费（支持切 Tab、选档位、拖滑块、右上角 `X` 关闭）；**点在浮窗外返回 `0` 全量透传原厂**（保留 Touch AF/AE 等原生触控）。

### 3.4 Cine Rail UI 管理器与 OpenVG 1.1 渲染器 (`s1_ui_mgr.c` + `s1_ui_render.c`)

- **原生零改 NAND 入口与名称同步**：挂钩原厂「设置 → 其他 → 在线使用手册」调用点 `0x005CAFD4`（`%4 == 0` `BL 0x006550C6`），并利用 PB1 字符串查询函数（`0x01032B40` / `0x01032B0E`）原生支持 `< 0x0F000000` 静态指针的特性，零 Hook 直接在 `0x05B38800` 内存指针表中将 `0x084F` / `0x0850` 指向 `S1_DK.BIN` `.rodata` 的多语言 UTF-16LE 文案（`Lutista+ 设置` / `Lutista+ 設定` / `Lutista+ Settings`），切换语言自动同步。
- **OpenVG 1.1 渲染安全四重门禁**：
  1. 挂钩 `05_postboot1.bin` 的两个 `eglSwapBuffers` 调用点（`0x00F6B2DC`, `0x00F72698`）及 `eglTerminate` / `eglDestroyContext`（维护 `egl_epoch` 防止休眠/切换显示后使用悬空 `VGPaint` 句柄）；
  2. 校验 `eglQueryAPI() == EGL_OPENVG_API`、`eglGetCurrentContext() != 0`、`eglGetCurrentSurface(EGL_DRAW) == surf`；
  3. 渲染前完整保存 **18 项 OpenVG 状态**（4 个矩阵 + Paint + Masking/Scissor/Blend/LineWidth/ClearColor 等），渲染后逐项还原；
  4. **纯整数 IEEE-754 float32 位打包**（`i32_to_f32` / `u8_to_f32`），使整个 `S1_DK.BIN` 保持 **100% Zero-FPU (`-mfloat-abi=soft`)**。
- **视口自适应（LCD / EVF 60fps / EVF 120fps / HDMI）**：
  - 读取 PB1 主 GUI OSD 描述符表 `0x049363A0[0..1]`（步长 `0x38`，精确匹配当前 `EGLSurface`，字段 `+0x0C=phys_scale_y, +0x18=win_w, +0x1C=win_h`）及活跃显示模式 `0x047952D4`（`0=LCD 1024×682`、`1=EVF 60fps 1600×1200`、`12=EVF 120fps 1600×600`），避免旧副表 `0x04960CB0` 在 EVF 下残留 LCD 尺寸造成 UI 半宽压缩。
  - 针对 **EVF 120fps**（使用 `1600×1200` 表面顶部 `1600×600` 区域并由显示硬件 `2×` 纵向拉伸，`phys_scale_y == 0x3F000000 (0.5f)`），渲染器保持 `1600×1200` 逻辑坐标系，并在 `load_base_path_matrix()` 中注入零 FPU 的 `Translate(0, surf_h/2) * Scale(1.0, 0.5)` 预补偿（同时将 1px 细线增厚至 2 逻辑像素），最终在 EVF 120fps 上还原完整 1:1 比例的全屏 4:3 菜单与双行浮窗。
- **复用原厂 FDL 矢量字库**：根据 `0x0479526C`（`2 = 简中`）自动解析 `"中文|English"` 双语字面量，调用 `0x00F737AC/B0/E6/B4` 渲染抗锯齿矢量文字，零自备字库体积开销。
- **大字号双行 Toast (`s1_ui_wrap_two_lines` + `noinline render_toast`)**：LCD 33px / EVF 42px 大字号，超宽文本按 UTF-8 字符与中英文标点边界均衡折行（最多 2 行，动态撑高卡片），显示时长 77 ticks（1.0s）。
- **主菜单与双行浮窗统一导航模型**：
  - 主菜单顶部 Tab 栏与列表焦点分明（选中 Tab 实心电影橙；进入列表后当前 Tab 顶边橙线自然延伸至列表区）；方向波轮（控制拨盘 `b0 0x04000000 / 0x08000000`）在主菜单全态**恒等同于 `▲ / ▼` 上下按键**；
  - 双行浮窗采用完全一致的 `TAB`（第一行焦点）↔ `VAL`（第二行焦点）方向键模型，方向波轮**恒等同于 `◀ / ▶` 左右按键**，同时**前后波轮始终保持直达双轴操控**（前波轮切第一行项，后波轮直接调第二行值）。
- **可插拔 UI 皮肤接口（Skin ABI v1, `firmware/abi/s1_ui_skin_abi.h`）**：
  - 通过 `S1UiSkinSdk` 在 `S1SdkApi` 尾部追加 `ui_skin_host` 与 `ui_register_skin`（保持 `abi_major=2, abi_minor=5` 并经 `struct_size` 校验，100% 兼容既有 `.S1P` 插件）；
  - Core 统一托管 OpenVG 18 项状态、FDL 字体、视口缩放、KV 持久化与文本输入，皮肤插件仅接收逻辑 `1024×682` 绘图原语与只读/受控主机回调；注册时强制校验 `owner_slot` 与槽位代码边界，`dram_sleep` 关机或渲染返回 0 时当帧无痕回退内置 Cine Rail 风格。

### 3.5 文件系统与大内存堆 (`s1_fs.c` + `s1_heap.c`)

- **`s1_fs.c`**：封装原厂 64 位 VFS（`0x00554058` 等）与 Linux `dfs` IPC 目录枚举（`0x0048F460` / `0x0048F54E`）。注意在 exFAT 上 `dfs` 目录枚举可能跳过非 ASCII/长文件名，因此 `LUT.S1P` 额外支持可选清单 `LUT\LIST.TXT` 补全全部文件名（支持中文与空格）。
- **`s1_heap.c`**：回收 `07_postboot3.bin` 尾部 3.06 MiB（`0x018B0000..0x01BBFFFF`），提供 64 字节对齐的空闲链表分配与相邻块合并，用于 `LUT.S1P` 约 ~1.1 MiB 工作集（17³/33³ 复合查找表、目录缓存、SMP 栈等），零占用原厂 RTOS 紧缺内存池。

### 3.6 拍照直出管线服务 (`s1_photo.c`)

核心负责安全拦截每一帧 JPEG 编码而不干扰原厂拍照/连拍：

1. **CDU JPEG 编码器入口 Hook (`0x005E00E0`, `%4==0` inline)**：统一覆盖全部 4 处 CH0/CH1 调用点。
2. **Still-DAG 硬件阶段序列化 (`0x0025B18C` / `0x0025B158` / `0x0025B178` / `0x0025AB40` / `0x0025A69C`)**：
   - DC-S1 V2.40 每个 DAG Stage 步长为 **`0x110` (272 B)**（区别于 S5 的 `0xE0`）。
   - 为避免 CDU 就地改写主图 YUV 时与并行的 Resizer 产生读写竞态，为共享同一 `y_addr` 的 `Resizer(kind=1)` → `CDU(kind=4/5)` 注入依赖边；
   - **原子超节点归并**：保留 `0x0025DD4E`（`stage+0x04 == 2/3` 相邻触发）与 `0x0026785C`（`kind==1 && stage+0x40 != 0` 成对 Resizer）的相邻耦合块，以稳定 Kahn 拓扑排序确保 `dep_mask` 严格满足原厂单遍前向扫描不变式（`bit < i`），并仅重映射 `ctx->cfg` 的 `0x1D8..0x1F0`（绝不误改 `0x1F4` 位标志）。
3. **双通道 CDU 分流（主图 `s_lane_main` + 照片缩略图 `s_lane_tiny`）与视频上下文严格过滤**：`< 1024×1024` 照片 EXIF/回放网格缩略图（如 160×120 / 320×212 / 800×600）走独立 `s_lane_tiny` 通道与单核烘焙，绝不阻塞 CH0 主图连拍；同时通过 `caller_lr ∈ [0x013F0000, 0x01890300)`（`07_postboot3` `VclCduJpegControlEnc`）、RTOS 录像三字标志与回放态 `disp_mode == 2`（含 `0x004BC3A4` 入口锁存）彻底排除视频文件、单张大封面与网格缩略图。
4. **公平 RTOS 让出票据锁 + 8 槽 LRU Exact-Once 规划器**：精确识别 Pass-1 全幅估测（`is_est=1, decimated=0`，Pass-2 跳重）、Pass-1 降采样估测（`decimated=1`）+ Pass-2 余量补全（`skip_step > 1`），保证每个像素在整张照片生命周期内**严格仅烘焙一次**。

### 3.7 统一 `uiTSK` 调度器与 LIFO 卸载注册表 (`s1_sched.c`, ABI v2.3)

- **单一核心心跳钩子 (`S1_SITE_UI_HEARTBEAT`, `0x002BD8AC`)**：由核心独家挂钩 `uiTSK` 主循环内的 `BL 0x00584530`（`UI_DisplayUpdate`，~77.16 Hz），在原厂调用返回后统一分发所有插件定时器与一次性延迟任务，避免多插件竞争同一心跳点。
- **零 FPU 安全调度 API**：
  - `sched_add_timer(period_ms, cb, ctx)` / `sched_del_timer(id)`：最多 16 路周期定时器（`period_ms == 0` 表示每 tick 触发，如 `LUT.S1P` 70 ms 防抖检查；`period_ms > 0` 按 `0x026E9E58` 1 ms RTOS 时钟节流）。
  - `sched_post_deferred(delay_ms, cb, ctx)`：最多 16 路一次性延迟任务，支持在 `KeyTask` 按钮回调中将阻塞 I/O 或 `dfs` IPC 安全投递回 `uiTSK` 执行。
- **LIFO 生命周期卸载 (`deinit_register`)**：最多 32 个卸载回调，支持按 `owner_slot` 在插件 `plugin_init()` 失败时触发 `S1_DEINIT_ROLLBACK`，以及在 `dram_sleep` 关机前以逆序（LIFO）触发 `S1_DEINIT_POWER_OFF`（在 `s1_sched_shutdown()` 与 `s1_hook_remove_all()` 之前运行，确保插件可安全还原 `.text` 补丁）。

---

## 4. `LUT.S1P` 实时调色与直出烘焙架构 (`firmware/plugins/`)

`LUT.S1P` 编译允许使用 Cortex-A7 NEON (`-mfpu=neon-vfpv4 -mfloat-abi=softfp`)，严格限制在 64 KiB 槽位内（当前 54.6 KiB：40.7 KiB payload + 13.9 KiB `.bss`）。

| 模块 | 职责与核心技术 |
| :--- | :--- |
| `lut_math.h` | 纯定点 Q8 17³/33³ 四面体插值（0-LSB 恒等精度）、双 LUT 串行复合（LUT1@str1 → LUT2@str2，同时产出 33³ + 17³ 子网格 + 9³ `0xBEEF`）、DC-S1 V2.40 `0x166000` 验证的 729 节点八分体 `s1_beef9_slot_off()` 双射 |
| `lut_parser.h` | 流式解析标准 `.CUBE`/`.CUB`（支持 `LUT_3D_SIZE` 17/33/65）与紧凑二进制缓存 `CACHE\*.S1L`；实机实时切换直接合并首读 `CACHE\*.S1L`（跳过原 `.cube` 头尾指纹重读，17³ 仅 2 次读卡 + 完整负载 CRC32 校验），缺缓存时弹双行 Toast 拒绝在线卡顿生成；完整原文件指纹校验保留于批量「生成高速缓存」 |
| `lut_lv_avio.h` | 挂钩 AVIO 硬件 9³ LUT 入口（`0x004A4B24`, `0x004A4C00`），采用 **乒乓双缓冲 (`s_beef_buf[2]`)** + `dcache_clean` 绑定至硬件 Slot 1 (`0x026CE0FC[1]`)；检测回放/自动检视（`0x026D1C64 == 2`）时自动恢复原厂 Slot 1 防止双重叠加 |
| `lut_smp_pool.h` | **3-Core ThreadX SMP 瞬态工作池**：在 `pri 213`（100% 空闲优先级段，严格高于三核 WFI Idle `217/218/219` 且低于全部实时相机任务）创建 2 个绑定至兄弟核的休眠 uITRON 任务，每次主图烘焙通过 `sta_tsk()` 唤醒并行切分，完成自然退出回 `TTS_DMT`；含 `init_lock`、实时 `tcb_tbl` 有效性核验与 5 秒看门狗防死锁；单核 QEMU 环境自动退化为 `1C` |
| `lut_bake.h` | NEON 矢量化 NV16 (4:2:2) / NV12 (4:2:0) 原地烘焙内核、单色快速通道、2×2 Bayer 抖动（V-Log `0x0A`/`0x24` 自动切 5:6:5 强抖动防断层）、**Cached Pool 3 (`flags=0x0400`)** 极速路径 + 17³ L1 热表直出预览优化（Scheme 3：`w < 2560` 强制用 `comp_ycbcr17`） |
| `lut_plugin.c` | 三层格调联动模型（主开关 → 自由 LUT / 预设组 → 仅 LUT1 绑定格调，关闭/未设置回退 STD）、通过 Core v2.3 `api->sched_add_timer(0, ...)` 实现 70 ms 防抖异步加载（连滚自动丢弃中间项、按 `SET`/`▲`/`BACK`/快门 0 ms 立即刷入）、异步后台批量缓存生成（带全屏锁定进度条模态）、全幅 Pass-1/双遍精确耗时遥测 (`ms`) |

---

## 5. `UNLOCK.S1P` 架构与 DC-S1 Linux `dfs`/`sdd.ko` 双核存储边界

`UNLOCK.S1P` 运行于 Slot 1 (`0x00E60000`)，全程 **Zero-FPU (`-mfloat-abi=soft`)**，总占用仅 `4,096 B`（`4,044 B` payload + `52 B` `.bss`），主菜单页签统一命名为 `UNLOCK`。

### 5.1 模块 A：Slot 2 (`B:`) SD 总线修复与 Linux `dfs` 实时诊断

- **DC-S1 与 DC-S5 的根本存储架构差异**：经实机与 `03_program.bin` / `28_dtb.bin` / `30_rootfs1.bin` 反汇编交叉证实，DC-S1 V2.40 运行期 `*(0x026D176C) == 0`，将 **Slot 1 (`A:`, CFexpress `nvmd.ko`) 与 Slot 2 (`B:`, SD `sdd.ko` @ `0x7C300000`) 统一路由至 Linux CPU3 (`usr/pvc/bin/dfs` + `lib/modules/3.18.18/extra/sdd.ko`)**，通过 IPC 通道 `0x12000` (`0x0048EBD0`) 通信；RTOS 侧 `03_program.bin` 中的 `SDD` 实例（`0x026E09CC`）属于未启用回退代码（实机恒为 `NULL`）。
- **零开销 `uiTSK` 实时诊断**：严格仅在 `uiTSK` 调用 `0x0048F662(1, &drv_b)`（`dfs cmd 0x21` 获取 Slot 2 句柄）与 `0x0048FF2A(drv_b, &bus_mode, &io_err)`（`dfs cmd 0x4D` → `sdd.ko` `Sdd_IocGetCardMode` + `ctx[0x3F4]` I/O 错误重试计数）。仅在开机 +400 ms、手动点击「刷新」或停留在 `UNLOCK` 页签时按 1.5 s 节流懒查询，Live View / 拍摄 / 录像期间零 IPC 开销。
- **回放 UHS-I 防误重挂与 Wi-Fi 保持 UHS-II (`0x002B3004`)**：
  - Linux `sdd.ko` 的 `Sdd_IocGetCardType (0x26A0)` 仅清除 bit 12 而保留 bit 14 (`0x4000`, `SD_SPEC4`)，导致 UHS-I v4+ 卡在 `dfs (0x24B20: tst r3, #0x4000)` 收到 `cmd 0x4E mode==2` 时误触发约 600 ms 的掉电重挂。
  - 插件在 `%4 == 0` 的 `S1_FW_SLOT_SET_BUS_MODE`（`0x002B3004`，2×16-bit 序言 `0x460CB570`，全固件全部 9 处调用点进入 `0x0048FF68` `dfs cmd 0x4E` 的唯一总入口）安装 Inline Hook，经 `0x002B18CE` 校验 `slot_obj` 并通过 `drv == drv_b` 严格隔离至 Slot 2（绝不触碰 `A:` CFexpress）。
  - 当真实 UHS-II 卡放行 `req_mode == 1`（Wi-Fi 降速）时记录 `s_sd_was_uhs2 = 1`，确保后续 `req_mode == 2` 仍能正常恢复 UHS-II；对于 UHS-I / DS / HS 卡则安全跳过 `req_mode == 2` 误重挂。开启实验项「Wi-Fi 保持 UHS-II」时同样在 Slot 2 上跳过 `req_mode == 1`。
- **已知架构边界（200 mA 电流限制）**：虽然 Linux `sdd.ko` 内核模块确实包含 `0x40 → 200 mA` 回退逻辑，但 `/dev/sdd` (`sdd_ioctl`) 与 `dfs` IPC 均未暴露 `SDD_Ioctl(0x33)` 覆盖通道，且 `sdd.ko` 位于 Linux LPAE 内核空间。遵循严格隔离原则，RTOS 侧 `.S1P` 插件不跨核修改 Linux 内核内存。

### 5.2 模块 B：视频录制时长解锁 (`07_postboot3.bin`)

- **三处 `%4 == 0` 原子 32 位代码字**：
  - `0x013F9B48`（主上限钳位：`0x462CD900` → `0xBF00D900`）、`0x013F78B0`（外层区域 1799 s 门禁：`0xD1042801` → `0xE0042801`）、`0x013F9A08`（`C ∈ {2,4}` 900 s 钳位：`0x4644D900` → `0xBF00D900`）。
  - 仅解除时长硬截断，**原厂过热保护、低电量与满卡停录路径零改动**。
- **三重安全门禁与生命周期还原**：
  1. **PB3 就绪校验**：双校验 `0x013F0000 == "LOAD"` 且 `0x049E200C == 0x80801000`；开机若尚未加载则通过 `sched_post_deferred` 延迟重试（最多 15 次 × 400 ms）。
  2. **严格指纹校验与读回验证**：全部 3 处必须严格匹配已知原厂字或补丁字才允许关中断原子写入 + `dcache_clean_inv` + `icache_sync_smp`，否则安全拒绝（Fail-Closed）。
  3. **三字双采样纯 RTOS 录像空闲门禁**：采样并内存屏障二次核对 `0x026D96BC`、`0x026D96C0`、`0x026DC700`（原厂菜单、取景、回放、拍照与冷启恒为 `0`，仅在视频录制启停与进行中非 `0`），杜绝录像热改 `.text`。
  4. **关机自动还原**：注册 `deinit_register(unlock_on_deinit)`，在 `dram_sleep` 阶段优先把 3 处代码字还原为原厂指令。

---

## 6. `TOOLS.S1P` 架构：关机快门帘保护 & MF 陷阱对焦 (`ABI v2.4`)

`TOOLS.S1P` 运行于 Slot 2 (`0x00E70000`)，全程 **Zero-FPU (`-mfloat-abi=soft`)**，总占用 `15.5 KiB`（`15,500 B` 打包体积，`.bss` `416 B`）。

### 6.1 核心 v2.4 支撑接口 (`S1SdkApi` v2.4)
- **虚拟快门注入与物理按键隔离 (`s1_key.c`)**：`key_set_virtual(S1_KEY_ID_SHUTTER_FULL, pressed)` 通过原厂 `uiTSK` 键注入入口 `0x00404470`（`0=PRESS, 2=REL`）释放/抬起虚拟全按快门；`key_is_phys_held()` 读取未被虚拟注入污染的硬件原始键态，确保物理全按快门随时零延迟接管。
- **零 FPU Live View HUD 叠加层 (`s1_ui_mgr.c` + `s1_ui_render.c`)**：插件通过 `ui_register_lv_hud()` 注册纯整数 `S1UiLvHudBox` 回调（千分比框坐标、状态、清晰度/阈值/基线），由核心在 `eglSwapBuffers` 内以 OpenVG 1.1 绘制对焦跟随框与右侧自动防出界竖向清晰度表，自动适配 Rear LCD (`1024×682`)、EVF 60fps (`1600×1200`) 与 EVF 120fps (`1600×600` 预补偿)。

### 6.2 MF 陷阱对焦管线 (`tools_trapfocus.h`)
- **精准机身门禁与原厂对焦框追踪**：
  - 有效 MF 模式：`*(u8*)(0x02906DC8 + 5) == 3`（融合机身拨杆、镜头 AF/MF 开关与无触点手动头）；
  - 驱动转盘：`0x028E8FC8+0x30` 硬件位 + `0x02906DC8+9` 逻辑档位双校验，仅放行单拍 (`2/0`)、连拍 I (`0/1`)、连拍 II (`7/11`)；
  - 对焦框实时坐标：`0x028FF950+0xEEA..+0xEF0`（MF 框 `cx,cy,w,h` @ `320×240`）配合 `0x02904D67 == 0` 居中标记，完整追踪触摸、摇杆移动、摇杆中键回中与波轮缩放。
- **ISP `L4` 线性亮度采样与 Top-K 单调边缘陡峭度 (MTF) 引擎**：
  - 从 Live View 主帧描述符 `0x03EB0FD0 + 0x188` 读取 ISP `L4` 流（`0x0056AB3A`：`64px/64B = 1 byte/px` 纯 8-bit 线性亮度，`432×288 S640`，结合 `0x02C3A134` 精确宽高；跳过 `fmt==0x2002` 硬件压缩面与非 3-in-4 打包的 `L5`）；
  - 单点计算 3 行/列平滑后的单调单像素斜率 `tf_mono_edge(a,b,c) = min(|c-a|, max(|b-a|, |c-b|))`（单像素高感噪点归零、虚焦斜坡减半、合焦阶跃保留 100%），除以 `±3px` 局部反差跨度 `+ 18`，经 32 档直方图（64 B 栈、O(1)）取最锐前 `12.5%`（`4~24` 点）求均值，消除纹理面积占比与对比度幅值偏置。
- **防连发锁存、黑屏保活与 16 组自定义预设**：
  - 独立 `single_latched` 标记在单拍击发瞬间置位，不受快门黑屏/自动回放切出取景态清除，仅在检测到真实松开半按后复位，配合 `220ms` 回归取景防抖门禁杜绝连发风暴；
  - 返回取景后 1 秒内每 `120ms` 补刷 + 稳态 `400ms` 轻保活，防止原厂拍后 OSD 清屏导致跟随框消失；
  - 16 组自定义灵敏度以单条 `264 B` KV Blob（`"tf_pr"`, magic `"TFP1"`）落盘 `S1_UD_A/B.BIN`，在主菜单全屏选择器与取景快速浮窗间无缝共享。

---

## 7. `REMOTE.S1P` + `S1_WEB.ELF` 架构：零改 NAND 纯内存 RTOS↔Linux 桥接 (`ABI v2.5`)

为实现机内高速无线导片、相册缩略图、远程插件操控与星级写入，同时**严格不修改机内 NAND / `30_rootfs1.bin` / `31_rootfs2.bin`**，`REMOTE.S1P`（Slot 3 @ `0x00E80000`）采用纯 RAM 按需自举方案（开机阶段 100% 只读，不触碰 Linux 内存）。

### 7.1 物理共享内存与零修改 Linux 内核自举 (`firmware/linux/s1_kstub.c`)
- **RTOS 物理直映视角**：RTOS 将 `0x80000000..0x8FFFFFFF` 以 `L1 attr 0x00011C02`（Non-Cacheable）1:1 映射。
- **已验证安全共享窗口 (`0x81060000..0x810F0FFF`, 580 KiB)**：位于 `slram1`（`0x80700000..0x810FFFFF`）尾部空洞，高于 `31_rootfs2.bin` SquashFS 实际末尾（`0x81052B68`）超过 `53 KiB`，低于 `slram1` 末端超过 `60 KiB`：
  - `0x81060000`（4 KiB）：`S1BridgeCtrl` 控制与 RPC 邮箱；
  - `0x81070000`（256 KiB）：回退 RPC 传输窗口；
  - `0x810B0000`（4 KiB）+ `0x810B1000`（256 KiB）：`S1_WEB.ELF` 暂存区。
- **单次自卸载自举桩 (`s1_kstub.bin`, `1,276 B`)**：写入 Linux 3.18.18 内核 `_etext` 永久零填充洞（`VA 0xC0498900`, `PA 0x82498900`，空洞 `1,776 B`），通过 SMP 缓存同步临时挂钩 `run_timer_softirq`（`0xC005BD20`）；首次软中断（~10 ms）立即恢复原指令并向 `system_wq` 投递 `kworker`，由内核线程完成：
  1. 一次性通过 `alloc_pages_exact(0xC0084BE4)` 在 Linux Lowmem（`0x82000000..0x83FFFFFF`）分配持久化 **512 KiB** `pfn_valid == 1` 物理内存；
  2. 将暂存的 `S1_WEB.ELF` 写入轮转路径 `/tmp/s1_web_0..7`（规避 `dram_sleep` 跨开关机热升级时的 `-ETXTBSY`），`msleep(100)` 等待 `delayed_fput` 后通过 `call_usermodehelper` 拉起守护进程。

### 7.2 7.7 MB/s 高速传输管线 (`S1_WEB.ELF` + `REMOTE.S1P`)
- **破除 Strongly-Ordered 瓶颈**：Linux `phys_mem_access_prot`（`0xC0016C60`）对非 `pfn_valid` 地址（如 `0x81070000`）强制 `AttrIndx=0`（Strongly-Ordered，单字吞吐约 2 MB/s）；通过 `alloc_pages_exact` 分配 `pfn_valid == 1` 内存后，`/dev/mem O_SYNC` 映射为 `AttrIndx=1`（Normal Non-Cacheable），配合 **32 字节 ARM `ldmia/stmia` 突发拷贝**、**RTOS 512 KiB `s1_heap` DMA 缓存** 与 **先唤醒 Linux 再后台并行预读下一块 512 KiB** 流水线，实测 5G STA 下载大体积 MOV/RAW 稳定 **~7.7 MB/s**（打满 MT6630 5G 纯 Wi-Fi 7.72 MB/s 物理上限；2.4G AP 实测 **3.42 MB/s**）。

### 7.3 核心 v2.5 远程 UI 反射、文本输入拦截与 XMP 原地打星
- **全插件零侵入同步**：`S1SdkApi` v2.5 新增 `ui_export_tree_json`、`ui_remote_invoke`、`ui_remote_text_query`、`ui_remote_text_submit`。网页触发任何调用 `ui_open_text_input()` 的插件动作时，`s1_ui_mgr.c` 自动拦截并把提示元信息返回给网页弹窗（不弹相机键盘、取景态可用、支持两步连续输入）。
- **流式零压缩打包与原地 1 字节打星**：`POST /api/zip` 以 ZIP `STORE` 模式 + Data Descriptor + `Transfer-Encoding: chunked` 边读卡边算 IEEE CRC32 输出，零额外内存占用；`GET /api/thumb` 在 128 KiB/512 KiB 读缓冲中做完整 JPEG 标记解析（跳过 `APPn` 段）并同步提取 `<xmp:Rating>` 经 `X-S1-Rating` 返回；`POST /api/rating` 通过 `OPEN_EXISTING + READ_WRITE (mode=2)` 原地仅覆写 `<xmp:Rating>X</xmp:Rating>` 的 1 个数字字节，严格不截断原文件。

---

## 8. `ASTRO.S1P` 架构：零手机双帧自动校准与三轴 IBIS 赤道仪

`ASTRO.S1P` 运行于 Slot 5 (`0x00EA0000`)，全程 **Zero-FPU (`-mfloat-abi=soft`)**、零 libgcc 依赖（自研 64 位整除 `astro_udiv64` / `astro_sdiv64` 与整数开方 `astro_isqrt64`），打包体积约 `10.3 KiB`（`.bss` `1,036 B`）。

### 8.1 原厂 IBIS (`BIS`) 闭环驱动与实测几何极性
- **Hook 站点**：挂钩 BIS 周期任务 `0x002F0418` 内的 `%4 == 0` 站点 `S1_SITE_BIS_TICK_BL = 0x002F04C4`（`BL 0x002F303E`，无论原厂菜单防抖开或关均常驻运行，且执行时机位于原厂模式切换之后）。
- **原生 3 轴物理闭环接口**：直接复用 `0x004C5B82`（`BIS_SET_MODE`：`1` = 霍尔位置目标保持，`3` = 陀螺仪防抖）与 `0x004C5B98`（`BIS_SET_POS_0P1UM(x_0p1um, y_0p1um, roll_mdeg)`，由具备 VFP 上下文的 BIS 任务线程内调用，自动套用本机三线圈臂长 `+11.24 / -11.24 / -14.05 mm` 与霍尔增益 `0x0283566C`）。
- **精确曝光窗口**：读取 `0x0283F68C` bit 0（`S1_VA_BIS_EXP_FLAGS_U16`，机械/电子快门通用），精确捕获两次校准短曝的快门中点时间戳 `t1, t2` 与长曝经过时间 `elapsed`。
- **实机验证物理极性与行程边界**：
  - 像素间距 `5.94 µm/px`（`@ 6000×4000`）；实测物理坐标极性为 `X = -1`、`Y = +1`、`Roll = +1`；
  - 实机单边软限位 `X ≈ 1372 µm`、`Y ≈ 1443 µm`、`Roll ≈ 1.71°`（对照 `14_eep_fix.bin` `0x6D80..0x6D9E` 常规焦距插值表 `0.40..1.32 mm` 与维护测试配置 `0x6D8E = 1.600 mm`），软件安全档位设为 `500 / 800 / 1000 / 1200 µm` + `±1.50°` Roll 硬限幅。

### 8.2 纯定点星点提取与两轮刚体求解 (`astro_math.h`)
- **局部外环背景与抗干扰星点提取**：以 8×8 网格 25% 分位数 + 同行 L1 局部反差预筛，对每个 5×5 局部峰计算 8 点外环中位数 `ring_med`；单像素坏点剔除（4 邻域）与大光斑剔除（`ring[6]`）均相对 `ring_med` 局部判定，完全免疫城市光害梯度与暗山体地景剪影。
- **RANSAC + 2 轮 2D Procrustes 求解**：Stage A 在 `5.0 px` 容差下做平移共识（以 `0.35..160 px` 位移门禁排除静止热噪点与地面前景）；Stage B.1 闭式求解初版旋转角与中心平移，Stage B.2 用刚体变换重投影全画幅在 `2.5 px` 内召回极区大场旋下的全部四角星点并二次闭式精算，输出 `(vx, vy, vr)` 速度向量。
- **死锁防护与持久化**：`astro_on_photo_pass()` 以只读标志 `S1_PHOTO_FLAG_NO_DAG_SERIAL | S1_PHOTO_FLAG_NV12` 挂载 `s1_photo`，在持有 `s_cdu_lock` 期间严禁同步调用 `photo_set_active()` 或 `kv_flush()`，统一通过 `s1_sched_post_deferred` 投递回 `uiTSK` 完成关停钩子、保存 `"AST1"` KV 校准块与 ~2.8s 提示弹窗。

### 8.3 三轴同步对称预偏移 (`-R → 0 → +R`) 与静音滑移
- 进入 `ASTRO_MODE_TRACK` 后，`astro_compute_preshift()` 同步取平移半程 `rmax / speed` 与场旋半程 `1.50° / |vr|` 的最小值 `T_half`，计算三轴共同起点 `(-x0, -y0, -r0)`，经统一 **`400 ms` 线性静音滑移引擎** 提前停驻在 `-R` 边界；
- 曝光上升沿锁存当前实际坐标为起点（零阶跃抖动），使三轴同步穿过 `(0, 0, 0)` 并在 `2 × T_half` 同步抵达 `+R`，在不突破安全限位的前提下将可用曝光时长翻倍。

---

## 9. 双卡槽加载优先级规则 (`A:` CFexpress vs `B:` SD)

1. **程序与配置（`S1_DK.BIN`, `S1_PLUG.LST`, `*.S1P`, `S1_UD_A/B.BIN`）**：
   - Stage-1 固定按 **`A:` (Slot 1, CFexpress) 优先 → `B:` (Slot 2, SD) 备选** 的顺序寻找 `S1_DK.BIN`。
   - 哪张卡命中了 `S1_DK.BIN`，后续的 `S1_PLUG.LST`、所有 `.S1P` 插件以及 `S1_UD_A/B.BIN` KV 配置**全部严格跟随该启动卡**，绝不跨卡混装。
2. **LUT 资源目录（`A:\LUT\` 与 `B:\LUT\`）**：
   - `LUT.S1P` 会同时扫描两张卡并合并目录：先扫 `A:\LUT\`，再扫 `B:\LUT\`（最多共 64 个）。
   - 每条目录项记录自身的 `drive`（`0=A:`, `1=B:`），加载缓存与批量生成 `CACHE\*.S1L` 均回写至各自所属的卡。
   - 当按文件名查找（如恢复已保存配置）遇到两张卡存在**同名 LUT**时，`find_catalog_by_fname()` 从头顺序匹配，因此 **`A:`（CFexpress）优先于 `B:`（SD）**。
