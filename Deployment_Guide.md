# Lutista+ 用户部署指南

适用于 **Panasonic LUMIX DC-S1（MC892）V2.40** 和配套的 Stage-1 ABI 2.0 底座。S1R、S1H、S1 II 等其他机型请停止操作。Lutista+ 是社区项目，写入机身固件可能导致无法开机或丢失校准数据。

**已经能打开 Lutista+ 菜单的用户，直接看第 5 节。** 日常更新只换卡上文件。换卡、格式化卡、丢失插件或菜单不显示，都不需要先重刷 NAND。

| 机身现状 | 从哪里开始 |
| --- | --- |
| 原厂机身，或不确定是否安装过底座 | 第 1 节，先确认机型、版本和安装记录 |
| 已确认装有兼容底座，第一次用 Lutista+ 或换新卡 | 第 2 节，准备启动卡 |
| 能打开菜单，尚未保存本机备份 | 第 3 节，导出和检查备份 |
| 更新后异常，想暂时停用或退回旧版 | 第 6 节，先排除双卡和版本混用 |

## 1. 首次部署前，确认 NAND 底座

**机身 NAND** 保存断电后仍然存在的 Stage-1 引导程序。**存储卡** 上的 `S1_DK.BIN` 是 Stage-2 核心，负责加载插件。两者由不同仓库提供。

### 1.1 先判断是否已经安装

1. 在 **MENU → 设置（扳手）→ 其他 → 版本显示** 记录机身型号和固件版本。相同的版本号可能对应不同安装状态。已开通 SFU 也不能据此判断底座是否存在。
2. 如果有以前能用的启动卡，正常关机后只插这一张卡，开机进入 **设置 → 其他 → 在线使用手册**。能看到 Lutista+ 菜单，就已经具备卡端加载能力。
3. 如果打开的是原厂帮助页，先按第 2 节核对卡包，再看第 6 节。没有安装记录且无法确认底座时，先停止写入，向原安装方核实。

### 1.2 区分三种容易混淆的文件

| 文件 | 用途与处理 |
| --- | --- |
| 松下官方下载的 `S1___V24.zip`，解压后为 `S1___V24.bin` | 原厂更新包。安装原厂 V2.40 不会增加 Lutista+ 的卡启动功能。 |
| 配套 devkit 的 Stage-1 + Safe-Gate v2 机身更新包 | 导出路径为 `step1_flash_firmware/S1___V24.bin`（精确 `90,226,176` 字节，容器版本号 `0x0241`）。与原厂包分目录保存，按来源、版本和发布方提供的 SHA-256 区分。 |
| `candidate_stage1_safe.bin` | 仅供 QEMU 仿真，严禁写入实体机 NAND。 |

### 1.3 原厂 V2.40 首次安装 Stage-1 底座

若机身已是官方 **DC-S1 V2.40**（低于 V2.40 请先按[松下 DC-S1 下载页](https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/ff/dl/s1.html)升级至原厂 V2.40），且尚未安装 Stage-1 底座，需通过配套仓库 **[qh7574/lumix-s1-devkit](https://github.com/qh7574/lumix-s1-devkit)** 完成一次性底座刷写。完成后，后续安装或升级 Lutista+ 不再需要重复此节。

#### 步骤 1：获取或构建底座包 `S1___V24.bin`

- **使用可信发布包**：确认文件为 Stage-1 ABI 2.0 + Safe-Gate v2 配套版本（大小 `90,226,176` 字节），并在电脑上核对 SHA-256（Windows 可用 `Get-FileHash -Algorithm SHA256 .\S1___V24.bin`，不要拿 ZIP 的摘要核对 BIN）。
- **从 `lumix-s1-devkit` 本地自行构建**（需 Linux / WSL2、`arm-none-eabi-gcc`、`gcc`、`Python 3.10+`、官方原厂 V2.40 包及用户自行准备的 32 位十六进制 AES-5 密钥）：

```bash
export S1_AES5_KEY="<32-hex-chars>"
python3 -B s1-tools/updater-safe-gate/build_safe_updater.py
```

确认构建输出 PC 端严格审计 `SAFE TO FLASH (0 fails, 0 warns)` 及 12 项门禁自测全部通过。实机刷写包位于 `s1-tools/firmware/out/sd_card/step1_flash_firmware/S1___V24.bin`，对应摘要见同目录 `SHA256SUMS.txt`。

#### 步骤 2：准备单卡底座更新介质

1. 备份原有素材和机身设置，充满原厂电池（有条件建议配合稳压假电池）。
2. 准备一张在本机格式化好的空白 SD 或 CFexpress 卡。**只将 `S1___V24.bin` 复制到卡根目录**，此时不要放入 `S1_DK.BIN` 或任何 `.S1P` 插件。
3. 核对卡上副本的 SHA-256 一致后安全弹出，仅插入这一张卡。

#### 步骤 3：服务模式临时解除本次验签与菜单置灰

> 若机身此前已刷入含永久跳签补丁的自定义固件，可跳过本步骤，直接执行步骤 4。本步骤脚本依赖 `pyusb` / `libusb`；若在 WSL2 下操作，需先通过 `usbipd-win` 将 `04DA:2370` 透传到 WSL。

1. 在相机**关机**状态下，同时按住 **`PLAY + AF-ON`** 拨动电源开关开机，进入服务模式，用 USB 数据线连接电脑。
2. 在 `lumix-s1-devkit` 目录下确认电脑已枚举到设备 `04DA:2370`：

```bash
python3 s1-tools/reverse-utils/lumix_ram_dump.py list
```

3. 先执行只读检查，确认机身指纹匹配 V2.40（`0x0041CBFE == 0x2102`）：

```bash
python3 -B s1-tools/service-unlock/s1_menu_unlock.py --check-only
```

4. 写入两笔**易失性 RAM** 并等待脚本自动回读确认（仅写易失性 RAM，不写 Flash，断电即清零；逐组件 SHA-256 校验仍保留）：

```bash
python3 -B s1-tools/service-unlock/s1_menu_unlock.py
```

脚本会写入 `0x001C801A ← 0x0001`（本次更新跳过 ECDSA 整包验签）与 `0x0041CBFE ← 0x2104`（解除更新菜单项置灰）。若输出 `0x9C 写入被拒绝`、`类型字节异常` 或指纹不匹配，**立即停止操作**，切勿加 `--force` 强写或连续重试。

5. **关键：保持相机开机不断电，直接拔掉 USB 数据线。** 绝对不要关机或重启（否则易失性 RAM 修改会立刻失效）；拔线用于断开后台 USB 轮询，防止菜单再次被门控置灰。

#### 步骤 4：机身触发刷写并验收

1. 拔掉 USB 线后，立即在相机进入 **MENU → 设置（扳手）→ 其他 → 版本显示 → 固件更新**。因包内版本号 `0x0241 > 0x0240`，菜单应可正常识别并提示更新。菜单仍灰显、未识别或目标不符时停止，不要改名强刷。
2. 确认开始更新。写入期间保持供电，等待画面明确提示完成并自动重启。**切勿关机、拔电池、开卡仓或取卡。**
3. 重启完成后，因卡根目录尚无 `S1_DK.BIN`，Stage-1 会走纯原厂回退路径。先确认能正常进入取景、按键/对焦响应、打开菜单和回放。若机身不能正常启动，停止反复尝试并联系维修人员。
4. 正常关机，等写卡灯熄灭后**拔出电池静置至少 5 秒**，取出更新卡，将卡根目录的 `S1___V24.bin` 移出或删除，避免与日常启动卡混用。

完成以上四步后，进入第 2 节制作 Lutista+ 启动卡，并在首次进入菜单后立即按第 3 节保存本机 `S1_BAK.BIN`。

### 1.4 机身更新安全红线

- **严禁**将 `candidate_stage1_safe.bin`（QEMU 仿真用 NAND 镜像，无 BCH ECC）写入实体机。
- **严禁**通过服务模式发送任何写 Flash 命令（`0x9406`、`0x9606` 等），或读取未映射 RAM 地址。
- **严禁**在未确认固件版本为 DC-S1 V2.40 时对 `s1_menu_unlock.py` 使用 `--force`。
- 机身固件更新期间不要同时装载卡端 `S1_DK.BIN` 或 `.S1P` 插件；后文提到的冷启动方法仅用于正常关机后的卡端维护，不可在写 NAND 期间执行。

## 2. 制作 Lutista+ 启动卡

1. 从同一版 Lutista+ 卡包取文件。使用本地仓库时，目录是 `out/sd_card/`。不要混入 devkit 的示例核心或测试插件。
2. 首次建议只用一张卡。卡槽 1（CFexpress，机内 `A:`）和卡槽 2（SD，机内 `B:`）都可使用。两张卡都有启动文件时优先加载 `A:`。机内盘符与电脑分配的盘符无关。
3. 把目录里的内容复制到卡根目录。以 Windows 盘符 `F:` 为例，核心路径应为 `F:\S1_DK.BIN`，不要多套一层 `sd_card` 文件夹。

```text
F:\
├── S1_DK.BIN       核心
├── S1_PLUG.LST     插件清单
├── LUT.S1P         LUT 监看与照片处理
├── UNLOCK.S1P      扩展功能（视频解锁与 SD 修复）
├── TOOLS.S1P       实用小工具（关机快门帘保护、MF 陷阱对焦）
├── REMOTE.S1P      Wi-Fi 无线伴侣、网页控制与高速相册传输
├── BACKUP.S1P      本机 EEPROM 与校准数据备份
├── S1_WEB.ELF      REMOTE.S1P 按需加载的纯内存 Linux Web 服务
├── SHA256SUMS.txt  供电脑核对上述八个文件
└── LUT\            用户调色文件，可暂时留空
```

4. 首装保留默认清单和全部插件。用随包的校验清单核对**卡上副本**。以下两种方法任选一种。

**Windows PowerShell**（先把盘符改成实际卡盘符）

```powershell
$card = 'F:\'
$lines = Get-Content -LiteralPath (Join-Path $card 'SHA256SUMS.txt') -ErrorAction Stop
if ($lines.Count -ne 8) { throw '清单应包含八个文件' }
foreach ($line in $lines) {
    $expected, $name = $line -split '\s+', 2
    $actual = Get-FileHash -LiteralPath (Join-Path $card $name) -Algorithm SHA256 -ErrorAction Stop
    if ($actual.Hash -ne $expected) { throw "校验失败 $name" }
    Write-Output "通过 $name"
}
```

**Linux / WSL**（在实际挂载的卡根目录执行）

```bash
sha256sum -c SHA256SUMS.txt
```

八项都通过再安全弹出。随包清单可检查复制错误，包的来源仍需单独确认。相机关机后插卡，再开机。进入 **MENU → 设置（扳手）→ 其他 → 在线使用手册**，确认显示 Lutista+ 菜单，默认包应按顺序显示 `LUT`、`UNLOCK`、`TOOLS`、`REMOTE` 和 `BACKUP` 页签。

## 3. 首次启动后，保存本机备份

`BACKUP.S1P` 初始化时会尝试在**实际启动卡根目录**生成 `S1_BAK.BIN`。这是底座安装后导出的 512 KiB EEPROM 与校准数据，另含 64 字节校验信息。它不能替代刷写前的备份，也不能作为整机 NAND 恢复镜像。

1. 打开 **BACKUP → 备份状态**。需要手动导出时，选择 **导出 512K EEPROM → 立即导出** 并确认。等待写入结束。
2. 正常关机，待写卡指示灯熄灭后取卡。在电脑上查看文件属性，确认**大小为 524,352 字节**，查看“大小”而非“占用空间”。
3. 按机身和日期分目录保存两份副本。文件包含本机数据，请勿上传或与其他机身共用。
4. **已有同名文件时插件会跳过写入**，手动导出也一样。换机使用同一张卡、文件大小异常或校验失败时，先将旧文件移到电脑单独保存，确认卡根目录不再有同名文件，再插卡冷启动并重新检查。

如电脑有 Python 3，可在保存备份的目录运行以下 Python 代码，检查文件格式和数据区的两项校验值。仅凭文件大小无法判断数据是否完整。

```python
from pathlib import Path
import hashlib
import zlib

raw = Path("S1_BAK.BIN").read_bytes()
data, footer = raw[:524288], raw[524288:]
if len(raw) != 524352 or footer[:6] != b"S1BK\x02\x00":
    raise SystemExit("长度或备份格式异常")
if zlib.crc32(data) != int.from_bytes(footer[24:28], "little"):
    raise SystemExit("CRC32 校验失败")
if hashlib.sha256(data).digest() != footer[32:64]:
    raise SystemExit("SHA-256 校验失败")
print("S1BK v2 数据区校验通过")
```

## 4. 首次使用与验收

- **基本拍摄**　保持默认设置，先拍一张照片并回放，再短录一段常用规格的视频并回放。确认写卡和关机正常，再逐项启用扩展功能。
- **添加 LUT**　将 `.cube` 或 `.cub` 放入卡根目录的 `LUT\`。在 **LUT → 刷新卡内 LUT → 生成高速缓存** 完成后再选择。已有预烘焙的 `.S1L` 可直接放入该目录。文件名含中文或空格而未列出时，在 `LUT\LIST.TXT` 中每行填写一个完整文件名，含扩展名。
- **日常入口**　在取景界面默认长按曝光补偿键可打开快速浮窗。按键、预设和各项开关详见[机身操作指南](../USER_GUIDE.md)。

## 5. 后续更新与换卡

**只更新 Lutista+ 时，无需进入“固件更新”，也无需复制任何 `S1___V*.bin`。** 有备用卡时，建议先在新卡上完成第 2 节，保留旧卡用于回退。

| 卡上的内容 | 更新时如何处理 |
| --- | --- |
| `S1_DK.BIN`、`S1_PLUG.LST`、五个 `.S1P`、`S1_WEB.ELF`、`SHA256SUMS.txt` | 先备份旧版，再用同一新版整套替换 |
| `S1_UD_A.BIN`、`S1_UD_B.BIN` | 运行时生成的两份轮换配置，存在的都保留并一起备份。A/B 后缀与卡槽无关 |
| `LUT\`，含 `LIST.TXT`、原始 LUT 和 `CACHE\` | 保留用户文件，不用空目录覆盖或同步删除 |
| `S1_BAK.BIN` | 保留并另存到电脑。换机时按第 3 节分开管理 |
| `DCIM\` 等拍摄目录 | 无需改动，换卡前确认素材已备份 |

1. 停止录制和缓存生成，等待写卡完成，拨至 **OFF**。等相机完全关机、写卡灯熄灭后取卡。
2. 在电脑上将旧程序、清单和配置按版本一起备份。使用新版文件覆盖上表第一行，按第 2 节重新核对八项校验值。若曾自行精简插件，先用新版默认清单验收。
3. 安全弹出卡。要确保彻底冷启动，可在完全关机且无外接供电时取出电池，等待至少 **5 秒**，插好启动卡、装回电池再开机。Lutista+ 支持正常关机卸载，devkit 对更换核心或插件建议冷启动，以免休眠状态干扰判断。
4. 重做第 4 节的拍摄检查，确认配置和 LUT 可用。只添加 LUT 时，按第 4 节刷新即可。

## 6. 停用、回退和排障

| 现象或目的 | 处理顺序 |
| --- | --- |
| 更新后仍像旧版 | 检查另一张卡是否仍有旧核心。只插更新过的卡，执行第 5 节冷启动 |
| 进入原厂帮助页 | 检查卡根目录层级、隐藏扩展名、五项校验和底座安装记录。不要据此直接重刷 |
| 菜单能打开但缺页签 | 核对同版 `S1_PLUG.LST` 和对应 `.S1P` 是否都在启动卡根目录，恢复整套默认包 |
| 未生成备份 | 检查实际启动卡、写保护、可用空间及已有同名文件，再按第 3 节处理 |
| 暂时停用全部插件 | 完全关机后取出两张卡，或将两张卡根目录的 `S1_DK.BIN` 移到电脑，再冷启动。需要拍摄时用不含核心的卡 |
| 退回旧版 | 关机后换回旧卡，或恢复同一版核心、清单、插件和校验清单。配置异常时先另存现有配置，再恢复更新前配套的配置文件，避免新旧两代混用 |
| 无启动卡冷启动仍异常 | 停止反复刷写，记录机型、版本、异常画面和最近一次操作，联系维护者或维修人员 |

**停用卡端程序后，Stage-1 仍保留在 NAND 中。** 如需彻底恢复原厂机身固件，应先确认该机身支持的官方恢复方式。不要把 EEPROM 备份、模拟器镜像或其他机身的数据写回 NAND。

## 参考资料

- [lumix-s1-devkit 的实机验证记录](https://github.com/qh7574/lumix-s1-devkit/blob/9eb3839/CURRENT.md)、[底座工具说明](https://github.com/qh7574/lumix-s1-devkit/blob/9eb3839/s1-tools/README.md)与[服务模式首次解锁说明](https://github.com/qh7574/lumix-s1-devkit/blob/9eb3839/s1-tools/service-unlock/README.md)记录了 Stage-1 构建、服务模式解锁、测试范围和冷启动建议。
- Lutista+ 的[卡包生成脚本](../tools/build_lutista.py)和[备份插件实现](../firmware/plugins/backup_plugin.c)对应本文的文件清单、备份格式与同名文件处理逻辑。
