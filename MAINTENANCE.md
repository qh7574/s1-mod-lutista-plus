# Lutista+ 工程维护、开发规范与实机排障手册

本文档面向项目维护者与后续开发 Agent，完整收录构建与测试流水线、不可逾越的硬件安全铁律、全部固件 Hook 台账、新插件接入模板及历次实机排障经验。

> 相关文档：[项目总览 (README.md)](README.md) · [系统架构全景 (ARCHITECTURE.md)](ARCHITECTURE.md) · [实机部署与操作指南 (USER_GUIDE.md)](USER_GUIDE.md)

---

## 1. 开发环境与构建测试命令

### 1.1 依赖工具链
- 宿主机测试：`gcc`（x86_64 Linux，支持 `-Wall -Wextra -Werror`）
- ARM 交叉编译：`arm-none-eabi-gcc`, `arm-none-eabi-objcopy`, `arm-none-eabi-objdump`, `arm-none-eabi-nm`, `arm-none-eabi-size`
- Python 3.10+（构建、审计与 `.S1L` 离线转换工具，零第三方 pip 依赖）

### 1.2 核心命令

```bash
# 在仓库根目录执行：

# 1. 一键全量执行：x86 宿主单测 (Core + LUT + UNLOCK + TOOLS + REMOTE + ASTRO) -> ARM 交叉编译 -> 安全门禁审计 -> 导出 out/sd_card/
python3 -B tools/build_lutista.py

# 2. 单独检查编译产物各函数栈深 (.su，硬门禁 <= 1024 B)
python3 -c '
import glob
rows = []
for p in glob.glob("build/*.su"):
    for ln in open(p):
        ps = ln.strip().split("\t")
        if len(ps) >= 2: rows.append((int(ps[1]), p.split("/")[-1], ps[0]))
for sz, fn, sym in sorted(rows, reverse=True)[:15]:
    print(f"{sz:4d} B  {fn:28s}  {sym}")
'

# 3. 离线将 PC 端 .cube/.cub 文件转换为机内即插即用的 .S1L（支持 17^3 / 33^3 与格调标签嵌入）
python3 -B tools/bake_s1l.py --help

# 4. GPU080 QEMU 端到端 UI 验收（需本地克隆并构建 qh7574/lumix-s1-devkit，可通过 S1_DEVKIT_ROOT 指定路径）
S1_DEVKIT_ROOT=../S1 python3 -B tools/verify_lutista_qemu.py
```

> **路径提醒**：若本地克隆目录名包含字面加号 `+`（如 `s1-mod-lutista+`），在 shell 脚本与命令行中请始终使用双引号包裹路径。

---

## 2. 不可逾越的实机安全铁律与自动门禁

`tools/build_lutista.py` 在每次打包时强制执行以下自动门禁，任何一项违背都会直接阻断构建；同时开发者必须遵守下列运行时红线：

### 2.1 编译期自动审计门禁 (`audit_elf_and_stack`)
1. **Core 与常规插件 Zero-FPU 铁律**：`S1_DK.BIN` 及默认 `.S1P`（如 `UNLOCK.S1P`、`BACKUP.S1P`）必须以 `-mfloat-abi=soft` 编译，且反汇编中 **0 条 VFP/NEON 指令**（防止破坏原厂无惰性上下文保存的中断/UI 线程 FPU 寄存器；仅显式声明 `allow_neon=True` 的 `LUT.S1P` 允许 NEON）。
2. **全局 Zero-ARM-BLX 铁律**：`S1_DK.BIN` 及全部 `.S1P` 反汇编中 **0 条 `blx 0x...` 立即数切 ARM 状态指令**（所有固件跳转必须是 Thumb `| 1u`）。
3. **单函数栈上限 `<= 1024 B`**：所有 `.su` 文件中单个函数栈帧不得超过 `1024 B`（`uiTSK` 与 RTOS 任务栈极其紧缺；大数组必须放 `static` / `s1_heap`，局部较大的辅助渲染函数如 `render_toast`、`s1_ui_on_touch` 须标 `__attribute__((noinline))` 避免内联叠加调用方栈帧）。
4. **严格对齐访问**：始终携带 `-mno-unaligned-access`，线格式（KV / `.S1L` / CDU 参数）严禁强转非对齐指针。
5. **容量与头部强校验**：`S1_DK.BIN` (`payload + bss <= 256 KiB`)，单个 `.S1P` (`payload + bss <= 64 KiB`)，打包自动写入 64 字节头（IEEE CRC32 + SHA-256）。

### 2.2 运行时架构红线
6. **Hook 地址强制 `% 4 == 0`**：`s1_hook_bl` / `s1_hook_inline` 只允许 4 字节对齐且单条 32 位指令覆盖（`% 4 == 2` 会跨双字撕裂，在三核 SMP 上极易引发瞬态非法指令异常）。
7. **禁止在 `eglSwapBuffers` 渲染回调中做任何存储卡 I/O**：渲染回调运行在图形绘制热路径上，KV 写盘、目录扫描、LUT 加载严禁在 `s1_ui_render.c` 内发生。
8. **禁止在非 `uiTSK` 后台线程调用原厂 UI / AVIO / Style API**：后台线程（如异步批量建缓存）只能做纯 RAM/VFS 运算并通过 `volatile` 标志（如 `s_deferred_uitsk_sync`）或直接写脏位 `0x026D22D8` 交回 `uiTSK` 执行原厂调用。
9. **绝不清除未映射的硬件拨杆位**：拦截按键包 `pkt[0..11]` 时只能屏蔽 `S1_KEY_USER_MASK_B0`（`0x0FF86FFFu`，含控制拨盘 `0x0C000000`）/ `B1` / `B2`，严禁把电源开关、模式拨盘、驱动拨盘、卡门检测位清零。
10. **ABI 只增不改**：`S1Stage1Abi` (`s1_stage1_abi.h`) 已随实机 NAND 永久冻结；`S1SdkApi` (`s1_sdk_abi.h`) 新增接口必须严格追加到结构体末尾并递增 `S1_SDK_ABI_MINOR`。

---

## 3. 已验证固件符号与 Hook 点台账 (DC-S1 V2.40 / MC892)

单一真相源位于 [`firmware/abi/s1_fw_syms.h`](firmware/abi/s1_fw_syms.h)。以下为当前运行时实际挂钩的全部激活站点：

| 模块 | 地址 | 对齐 | 方式 | 所属域 | 原厂目标 / 含义 | `dram_sleep` 自动还原 |
| :--- | :--- | :---: | :---: | :--- | :--- | :---: |
| `s1_core_main` | `0x00384BC4` | `%4==0` | `BL` | `03_program` | `BL 0x0038730C` (`power_off_dram_sleep` 关机前卸载钩子) | 是 |
| `s1_key` | `0x00403C8C` | `%4==0` | `BL` | `03_program` | `BL 0x00403B6E` (`KEY_FILTER_A` 硬件按键主包过滤) | 是 |
| `s1_key` | `0x004044F4` | `%4==0` | `BL` | `03_program` | `BL 0x00403B6E` (`KEY_FILTER_B` 脚本/注入按键包过滤) | 是 |
| `s1_ui_mgr` | `0x005CAFD4` | `%4==0` | `BL` | `03_program` | `BL 0x006550C6` (设置 → 其他 → Lutista+ 设置/原在线使用手册入口) | 是 |
| `s1_ui_mgr` | `0x005F1654` | `%4==0` | `BL` | `03_program` | `BL 0x005D5EA8` (`uiTSK` 触摸消息 `0x124410` 消费后劫持点，`0x0291C6E0`) | 是 |
| `s1_ui_render` | `0x0038CA24` | `%4==0` | `INLINE` | `03_program` | `eglTerminate` (递增 `egl_epoch` 重置 GPU 句柄) | 是 |
| `s1_ui_render` | `0x00F6B2DC` | `%4==0` | `BL` | `05_postboot1` | `BL 0x0038F5E2` (`eglSwapBuffers` 主绘制路径) | 是 |
| `s1_ui_render` | `0x00F72698` | `%4==0` | `BL` | `05_postboot1` | `BL 0x0038F5E2` (`eglSwapBuffers` 备绘制路径) | 是 |
| `s1_ui_render` | `0x00F72504` | `%4==0` | `BL` | `05_postboot1` | `BL 0x0038ECF6` (`eglDestroyContext` 路径 0) | 是 |
| `s1_ui_render` | `0x00F72548` | `%4==0` | `BL` | `05_postboot1` | `BL 0x0038ECF6` (`eglDestroyContext` 路径 1) | 是 |
| `s1_photo` | `0x005E00E0` | `%4==0` | `INLINE` | `03_program` | CDU JPEG 编码器总入口（覆盖 CH0/CH1 全部 4 处调用） | 是 |
| `s1_photo` | `0x0025B18C` | `%4==0` | `BL` | `03_program` | `BL 0x0025A0DC` (主 Still-DAG 构建器) | 是 |
| `s1_photo` | `0x0025B158` | `%4==0` | `BL` | `03_program` | `BL 0x0025AE40` (备 Still-DAG 构建器 1) | 是 |
| `s1_photo` | `0x0025B178` | `%4==0` | `BL` | `03_program` | `BL 0x0025A8FE` (备 Still-DAG 构建器 2) | 是 |
| `s1_photo` | `0x0025AB40` | `%4==0` | `INLINE` | `03_program` | 备 Still-DAG 构建器 3（调用点 `0x25B166` 为 `%4==2` 故挂入口） | 是 |
| `s1_photo` | `0x0025A69C` | `%4==0` | `INLINE` | `03_program` | 备 Still-DAG 构建器 4（调用点 `0x25B17E` 为 `%4==2` 故挂入口） | 是 |
| `s1_sched` | `0x002BD8AC` | `%4==0` | `BL` | `03_program` | `BL 0x00584530` (`UI_DisplayUpdate` 统一 `uiTSK` 调度器，承载 `LUT.S1P` 防抖、`UNLOCK.S1P` 懒刷新与 `TOOLS.S1P` 16ms 陷阱对焦轮询) | 是 |
| `LUT.S1P` | `0x004A4B24` | `%4==0` | `BL` | `03_program` | `BL 0x004A552E` (`is_vlog_style` 实时监看格调放行) | 是 |
| `LUT.S1P` | `0x004A4C00` | `%4==0` | `BL` | `03_program` | `BL 0x004A4AD2` (`lv_lut_apply` AVIO 9³ 硬件 LUT 注入) | 是 |
| `LUT.S1P` | `0x0056C558` | `%4==0` | `BL` | `03_program` | `BL 0x002BEBC0` (AVIO 3D-LUT 唯一硬件推送总闸，回放态拦截 `cfg[0]==1`) | 是 |
| `LUT.S1P` | `0x004BC3A4` | `%4==0` | `BL` | `03_program` | `BL 0x0056596C` (紧邻 `set_disp_mode(2)` 前 6B，0ms 同步关断 AVIO LUT 并锁存回放入口) | 是 |
| `UNLOCK.S1P` | `0x002B3004` | `%4==0` | `INLINE` | `03_program` | `slot_set_bus_mode` (`0x460CB570` 2×16b 序言，`dfs cmd 0x4E` 唯一总入口，仅作用于 Slot 2 SD) | 是 |
| `TOOLS.S1P` | `0x004BCB20` | `%4==0` | `BL` | `03_program` | `BL 0x0055B24C`（关机 FSM State 4 常规关机路径，在 `dram_sleep` 前闭合机械快门帘） | 是 |
| `TOOLS.S1P` | `0x004BCF50` | `%4==0` | `BL` | `03_program` | `BL 0x0056517E`（关机 FSM State 6 备路径，与 State 4 经 CAS 互斥防重入） | 是 |
| `ASTRO.S1P` | `0x002F04C4` | `%4==0` | `BL` | `03_program` | `BL 0x002F303E`（BIS 周期任务 `0x002F0418` 内的 3 轴闭环伺服与对称预偏移钩子） | 是 |

#### 原子代码字补丁站点 (`07_postboot3`，由 `s1_deinit` 在 `dram_sleep` 前自动还原)

| 模块 | 地址 | 对齐 | 原厂 32-bit 字 | 补丁 32-bit 字 | 含义 |
| :--- | :--- | :---: | :--- | :--- | :--- |
| `UNLOCK.S1P` | `0x013F9B48` | `%4==0` | `0x462CD900` (`bls; mov r4, r5`) | `0xBF00D900` (`bls; nop`) | 主录制时长上限钳位（600s/900s/1799s） |
| `UNLOCK.S1P` | `0x013F78B0` | `%4==0` | `0xD1042801` (`cmp r0,#1; bne`) | `0xE0042801` (`cmp r0,#1; b`) | 外层区域 1799s 门禁 |
| `UNLOCK.S1P` | `0x013F9A08` | `%4==0` | `0x4644D900` (`bls; mov r4, r8`) | `0xBF00D900` (`bls; nop`) | `C ∈ {2,4}` 900s 内层钳位 |

---

## 4. 新增 `.S1P` 插件开发指南

### 4.1 槽位规划 (`0x00E50000..0x00F4FFFF`, 16 × 64 KiB)

| Slot | 基址 | 当前分配 |
| :---: | :--- | :--- |
| `0` | `0x00E50000` | `LUT.S1P`（实时 3D-LUT 监看与直出烘焙） |
| `1` | `0x00E60000` | `UNLOCK.S1P`（视频录制不限时与 Slot 2 SD 总线修复，Zero-FPU） |
| `2` | `0x00E70000` | `TOOLS.S1P`（实用小工具合集：关机快门帘、陷阱对焦、构图辅助、EI 与伪色监看，Zero-FPU） |
| `3` | `0x00E80000` | `REMOTE.S1P`（纯内存 Wi-Fi 伴侣、网页控制与高速相册传输，Zero-FPU） |
| `4` | `0x00E90000` | `BACKUP.S1P`（只读加密区/数据备份，Zero-FPU） |
| `5` | `0x00EA0000` | `ASTRO.S1P`（零手机双帧自动校准 + 三轴 IBIS 对称预偏移赤道仪，Zero-FPU） |
| `6` | `0x00EB0000` | `UI_STOCK.S1P`（可选仿松下原厂风格 UI 皮肤与快捷条，默认注释关闭，Zero-FPU） |
| `7..15` | `0x00EC0000..0x00F40000` | 空闲可用 |

### 4.2 插件接入最小骨架

```c
#include "s1_sdk_abi.h"

static const S1SdkApi *s_api = 0;
static int32_t s_demo_en = 0;

static const S1UiItem S_MAIN[] = {
    { .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 1u,
      .label = "示例开关|Demo Toggle", .u.toggle = { &s_demo_en, 0 } },
};
static const S1UiPluginDesc S_DESC = {
    .tab_title = "DEMO",
    .main_items = S_MAIN, .main_count = 1u,
    .float_items = 0, .float_count = 0u,
    .default_hotkey = S1_KEY_NONE, .default_float_en = 0u,
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != S1_SDK_ABI_MAJOR || api->abi_minor < 3u)
        return -1;
    s_api = api;
    return api->ui_register_plugin(&S_DESC) >= 0 ? 0 : -2;
}
```

接入步骤：
1. 在 `firmware/plugins/` 新增源码文件（文件名建议 FAT32 8.3 大写如 `MYMOD.S1P`）。
2. 在 `tools/build_lutista.py` 中调用 `build_blob(...)` 分配未占用的 `slot`，并加入 `S1_PLUG.LST` 与 `SHA256SUMS.txt`。
3. 编写对应 x86 宿主单测并运行 `python3 -B tools/build_lutista.py` 确保零警告且全部安全门禁通过。

---

## 5. 历次真机踩坑与排障知识库

| 症状 | 真实根因 | 已实施的根治方案 |
| :--- | :--- | :--- |
| 开关机热唤醒或中途换卡后连拍重启 | `dram_sleep` 保留 `0x00130000..0x00F50000` 但 `crt0` 清空原厂 `.bss`/TCB，旧 `S1_DK` 持有悬空 TCB 与内存池指针 | 在 `0x00384BC4` 安装 `hook_dram_sleep_teardown()`，关机前原子卸载全部 Hook 并清零 `env->loaded` |
| 连拍缓冲耗尽重启、第一张 RW2 变 0 字节 | Still-DAG 拓扑重排拆散了 `trig==2/3` 或 `Resizer+0x40!=0` 成对耦合阶段，且 CH1 160×120 缩略图抢锁引发抖动 | 原子超节点归并 + CH1 EXIF 缩略图无锁快跳（`s1_photo.c`） |
| 仅插 Slot 2 SD 卡点击刷新后报缺缓存 | 旧刷新逻辑未按卡槽正确区分或被空槽覆盖导致缓存路径探测失败 | 独立追踪 `drive` (`0=A:, 1=B:`) 并固化 5 轮 Slot-B 刷新回归测试 |
| 运行状态 `ms` 始终不显示（`SH:` 正常累加） | DC-S1 V2.40 主图 6000×4000 Pass-1 是全幅估测（`is_est=1, decimated=0`），Pass-2 跳重；旧代码按 `is_est` 过滤 | 改为严格按 `pass->decimated` 区分降采样与全幅，并增补纯 RAW 模式回退 |
| 长按浮窗需按 6~7 秒、Toast 显示过久 | 实机 `0x026D6E2C` 并非 1000 Hz，而是 `77.16 Hz`（约 `12.96 ms/tick`） | 校准 `S1_KEY_TICK_NOMINAL_MS = 13u`（长按 40 ticks ≈ 0.52s，Toast 77 ticks = 1.0s） |
| `S1_DK` 早期单核模式仅显示 `1C` | 首次烘焙前未预热 SMP 池且旧代码带 `cur_ptr` 误判 | 移除误判并在加载完成时执行 `s1_smp_pool_warmup()`，实机稳定 `3C` |
| exFAT 内存卡中文或长文件名 LUT 扫不出 | 原厂 Linux `dfs` IPC 目录接口在 exFAT 上会跳过部分长/非 ASCII 文件名 | 支持可选 `LUT\LIST.TXT` 清单自动补全，并与 `dfs` 枚举去重合并 |
| 异步生成缓存进度卡死/关机黑屏卡住 | 在后台工作线程直接调用了仅限 `uiTSK` 的原厂 `COMMIT_UI`/Style/AVIO 接口 | 进度条改写 `0x026D22D8` 脏标志，Style/AVIO 同步通过 `s_deferred_uitsk_sync` 延迟回 `uiTSK` 执行 |
| 主菜单内触摸穿透到底层原厂菜单 | 仅屏蔽物理按键包未拦截 `uiTSK` 触摸消息 `0x00124410` | 在 `0x005F1654`（`%4==0`）挂钩 `ui_on_touch_msg_free`，主菜单全量接管+清零，浮窗按内外区域智能透传 |
| 取景器（EVF 60/120fps）下浮窗与主面板被压缩至左半屏 | 旧视口检测读取 PB1 副表 `0x04960CB0`（EVF 下残留 LCD `1024×682`），且 EVF 120fps（`mode 12`）为 `1600×600` 顶半带叠加硬件 `2×` 纵向拉伸（`phys_scale_y = 0.5f`） | 改读 PB1 主 OSD 描述符 `0x049363A0`（按 `EGLSurface` 精确匹配）+ `0x047952D4`；EVF 120fps 在 `load_base_path_matrix()` 注入零 FPU `Translate(0, surf_h/2) * Scale(1.0, 0.5)` 预补偿 |
| `UNLOCK` 视频录制不限时在菜单内任何时候均报「录像中禁止修改」 | 早期空闲门禁读取了仅在 Live View 有效的 `0x029045B0`/`0x026D1894` 以及属于 PLL 时钟档位而非录像标志的 `0x026D9688` | 替换为三字双采样纯 RTOS 录像空闲门禁（`0x026D96BC` / `0x026D96C0` / `0x026DC700`），菜单/取景/回放/拍照/冷启均准确判为空闲 |
| DC-S1 实机 `UNLOCK` 的 SD B: 卡槽始终显示「无卡」 | DC-S1 上 `*(0x026D176C) == 0` 将 `A:`/`B:` 双槽统一交由 Linux CPU3 `dfs` + `sdd.ko` 管理，RTOS 侧 `0x026E09CC` 恒为 `NULL`；且 `0x0048FF2A` 的 `0x1030` 返回 `ctx[0x3F4]` 错误计数而非 `ioctl 7` `card_type` | 改为在 `uiTSK` 通过 `dfs` IPC `0x0048F662` (`cmd 0x21`) + `0x0048FF2A` (`cmd 0x4D`) 懒轮询实时状态，并在 `0x002B3004` (`cmd 0x4E` 总入口) 安装 Slot-2 隔离 Inline Hook |
| 陷阱对焦虚焦与合焦分数都在 `~860~900`、任何档位秒触发 | AVIO `P1`（`fmt==0x2002`）为 32×2 硬件压缩码流，ISP `L5`（`862×576 S1152`）为非 3-in-4 内部打包格式，逐字节梯度会把编码熵误判为极高锐度 | 严格过滤 `fmt==0x2002` 并跳过 `L5`，直接使用实机验证的 ISP `L4`（`0x03EB0FD0+0x188`, `432×288 S640` 纯 8-bit 线性亮度）+ Top-K 单调边缘陡峭度引擎 |
| 陷阱对焦单拍模式半按持续连拍甚至偶发卡死 | 快门黑屏/自动回放短暂离开取景态时 `tf_disarm_to_off()` 清除了 `TF_FSM_LATCHED`，回归取景态而手指仍半按时立刻重入待命并连发虚拟快门 | 引入独立持久锁存位 `single_latched`（击发瞬间置位，跨黑屏保留，仅在检测到真实松开半按时清零）+ `220ms` 回归取景冷却保护 |
| 陷阱对焦拍完回到取景后跟随框偶发消失，需按键/半按才恢复 | 原厂在拍后 `100~400ms` 完成 OSD 清绘，画面静止分数变化 `<3` 时未再调用 `ui_invalidate()` | 返回取景前 `1s` 内每 `120ms` 主动重绘 + 稳态 `400ms` 轻保活，彻底自愈 |
| `ASTRO.S1P` 拍完第 2 张校准后切追踪/回放/关机写入卡死 | `astro_on_photo_pass()` 运行在 `s1_photo` 持有非重入 `s_cdu_lock` 的 CDU 回调中，同步调用 `photo_set_active()` / `kv_flush()` 触发自死锁 | 将 `photo_set_active()`、`kv_set_blob/flush()` 与提示 Toast 全部通过 `s1_sched_post_deferred` 延迟投递到 `uiTSK` 执行，并在宿主单测中加入 `g_in_cdu_lock == 0` 断言门禁 |
| `ASTRO.S1P` 在城市光害梯度或带暗山体地景时漏检真星点 | 早期星点提取以全图 8×8 全局中位数 `bg_med` 与 `MAD` 计算外环剔除阈值 `thr_blob`，局部天空亮度高于全局阈值时会把真星点误判为大光斑 | 改用 25% 分位数 + 同行 L1 反差预筛，并对每颗星点计算自身 8 点外环中位数 `ring_med` 执行局部反差/坏点/大光斑剔除，配合极区 2 轮刚体匹配 |
| `ASTRO.S1P` 追踪态下回放后拨动关机，再次开机死机须抠电池 | 对称预偏移使 `s_bis_owned` 在非曝光态保持为 `1`，`astro_on_deinit()` 在 `dram_sleep` (`0x00384BC4`) 中调用了含 VFP 指令的 `0x004C5B98` 并写入已断电的 `0x7B00xxxx` BIS DSP 寄存器导致卸载崩溃（且 `hook_bis_tick` 在回放/关机时未主动放手） | `astro_on_deinit()` 严禁触碰 VFP / DSP 硬件；`hook_bis_tick()` 在 `disp_mode == 2`（回放）自动静音滑回居中释放、在 `POFF_REASON != 0`（关机）于活 BIS 线程内第一时间归中释放并停止干预，宿主单测固化零调用回归门禁 |

---

## 6. 实机部署、校验与纯原厂回滚

### 6.1 常规更新（无需重刷机内 NAND、无需抠电池）
1. 拨动相机电源开关至 **OFF**（触发 `dram_sleep` 自动卸载，等待写卡灯熄灭）。
2. 将 `out/sd_card/` 下的根目录 `S1_DK.BIN` 与 `LUTISTA\` 整目录（含 `S1_PLUG.LST`、`LUT.S1P`、`UNLOCK.S1P`、`TOOLS.S1P`、`REMOTE.S1P`、`ASTRO.S1P`、`BACKUP.S1P`、`UI_STOCK.S1P`、`S1_WEB.ELF`、`SHA256SUMS.txt`）拷贝至存储卡根目录。
3. 使用仓库内置零依赖校验脚本（或 `sha256sum -c LUTISTA/SHA256SUMS.txt`）核对卡内 10 个核心文件摘要与 `LUTISTA\SHA256SUMS.txt` 完全一致：
   ```powershell
   python .agents\skills\deploy-lutista-plus\scripts\verify_sd_card.py F:\
   ```
4. 插卡拨至 **ON**，Stage-1 自动完成双哈希校验并加载新版运行时。

### 6.2 紧急回退至纯原厂状态
- **拔卡或删除根目录 `S1_DK.BIN`**：下次开机 Stage-1 探测不到 `S1_DK.BIN` 即静默跳过，100% 运行原厂 V2.40 固件。
- **自动 BootGuard**：若某次错误构建导致 `S1_DK.BIN` 连续 2 次初始化失败，Stage-1 将自动锁定安全模式跳过加载。
