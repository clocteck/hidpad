# HID Pad

Version / 版本：**2.0.1**

[中文](#中文) · [English](#english)

设备资料：[HoloCubic 平台介绍](https://clocteck.com/pages/holocubic) · [ClocTeck 官网](https://clocteck.com/)

## 中文

2.0.1 新增网页手柄，支持触屏、键盘改键和断线自动释放。控制页和网页手柄页左上角均提供返回按钮。

让手柄进入配对模式，点击「扫描」。支持经典蓝牙的 S3 固件 1.220 及以上版本会搜索 2 轮。每轮先主动扫描 BLE 3 秒，间隔 0.2 秒，再搜索经典蓝牙 4 秒，随后读取新设备名称。基础时间约 14.4 秒，取名另计。页面合并两轮结果，显示名称、协议和地址末四位。可随时点选或停止。其他固件仅扫描 BLE。

1.3.5 将手柄事件任务的优先级从 2 提高到 6，便于在商店加载时及时处理输入。

1.3.6 将经典蓝牙轮询固定为 20 ms，页面只显示间隔，旧配置不会覆盖它。

2.0.0 后台按上次成功连接的手柄、其他符合条件的 BLE 手柄、新发现的经典 Xbox 的顺序尝试连接。经典蓝牙仅自动连接 Xbox。PS4、PS5 请手动选择。手动扫描始终由你选择，手动断开会暂停自动重连。

后台每轮被动扫描 BLE 2 秒，间隔 0.5 秒，再搜索经典蓝牙 3 秒，取名结束后按优先级连接。意外断开后依次等待 3、9、15 秒，随后以每轮开始时间为准，约 30 秒一轮。若手柄只在主动扫描时返回名称，首次请手动选择。

经典蓝牙支持 Xbox、PS4 和 PS5 的基础输入，具体型号仍需实测。连接后按一下按键。两个 HID 通道均已建立且收到有效报告后才会就绪。密钥缓存在内存中，重启或切换协议后可能需要重新配对。

1.1.1：恢复首选手柄不在场时自动连接其他受支持手柄；暂时关闭 Q34/Q36 无输入
通知时的主动断线恢复，全零扫描地址的根因仍在排查。

Holo / Cubic Lua 的常驻蓝牙手柄服务。连接一个手柄，将按键、双摇杆和扳机统一发布到 `controller` 的 `ble-main` 输入源，供游戏等应用使用。

网页 `/hidpad/` 提供扫描、连接、默认开启的自动连接、校准、死区和按键映射，支持简中、繁中、英文、日文。语言默认读取 `/sd/settings.json`，再回退到 `/sd/apps/settings.json` 的 `language` / `locale` / `lang` 字段，也可在页面右上角选择。

### 项目架构

```text
BLE / 经典蓝牙手柄 → hidpad.so → main.lua → controller / ble-main → 应用
                            ↕
                        Web / IPC
```

| 文件 | 职责 |
| --- | --- |
| [hidpad_module.c](src/main/hidpad_module.c) | BLE 扫描、配对、GATT 发现、订阅、连接状态机和厂商协议 |
| [classic_pad.inc](src/main/classic_pad.inc) / [classic_reports.inc](src/main/classic_reports.inc) | 经典蓝牙链路与手柄输入解码 |
| [hid_report_parser.c](src/main/hid_report_parser.c) | HID Report Map 解析与标准输入解码 |
| [main.lua](package/main.lua) | 配置、校准、映射、输入发布、Web API 和 `ble-controller` IPC |
| [main.html](package/main.html) / [info.html](package/info.html) | 控制页面 / 使用说明 |
| [tests](src/tests) | 输入解析、状态机及 Web/Lua 定向检查 |

支持事件回调的固件由独立 worker 串行处理 BLE；Web 命令区分已接收与执行完成。高频输入与低频诊断分开，详细诊断位于 `/hidpad/api/diagnostics`。

### 已有手柄协议支持

| 手柄 / 模式 | 当前适配 |
| --- | --- |
| Xbox BLE | 主要按键、双摇杆和 LT/RT；含 Elite 2 基础输入，不含拨片、震动 |
| Q34 / Q34U / Q36 | HID 描述符及部分 ShanWan 10 字节报告；无输入主动重连暂时关闭 |
| 飞智 BLE HID / 安卓智连 | 含八爪鱼 5 的厂商初始化与输入报告适配 |
| Xbox 经典蓝牙 | 3.x 和 4.8 报告，含独立 Home 键与 4.8 View 键 |
| PS4 DualShock 4、PS5 DualSense | 共用基础报告、PS4 和 PS5 扩展报告，含按键、双摇杆和扳机 |
| 通用 BLE HID 手柄 | 根据 Report Map 解析方向键、按键、摇杆和扳机 |

这是已实现的协议范围，不代表同品牌所有型号均已验证。暂不支持 USB 或 2.4G 接收器。**Q37 Pro D 档、GameSir Cyclone 2 尚未确认兼容**；扫描识别到名称不等于输入协议兼容。

### 如何增加手柄

1. **确认连接通路。**记录型号、固件版本、档位和广播名称，确认该模式提供 BLE。收集 GATT 服务、特征、CCCD、Report Map 和实际按键/摇杆输入报告。
2. **优先复用标准解析。**在 `hidpad_module.c` 的名称识别、`score_advertisement()` 和 profile 选择中加入有依据的条件；标准 HID 字段问题在 `hid_report_parser.c` 处理。不要仅凭品牌名强制套用 Xbox 或 Q36 协议。
3. **按需增加专用协议。**私有握手、特征订阅和报告解码放在 `hidpad_module.c`，仅对确认的型号/模式启用。CCCD 必须实际发现；复用现有 worker、连接状态机和标准输入结构，避免重复实现自动重连。
4. **检查并记录兼容性。**补充真实报告样本的解析用例，检查按键、摇杆、扳机、重复连接、手动断开、意外掉线及自动连接开关。成功后在支持表中注明型号、模式和限制。

### 构建与部署

模块依赖宿主提供的 `module_abi.h`。原生 S3 构建使用 [build-s3-module.ps1](tools/build-s3-module.ps1)，传入 `-Compiler`（`xtensa-esp32s3-elf-gcc.exe` 完整路径）与 `-ModuleAbiDir`（ABI 头文件目录）。脚本只构建模块，并更新 `package/modules/hidpad.so`。不同芯片需要使用匹配的工具链和宿主 ABI，不能共用预编译 `.so`。

将 `package/` 内容部署到 `/sd/apps/hidpad/`，保留设备上的 `config.json`，更新后重启 HID Pad 服务。运行包包括 `app.info`、`main.lua`、`main.html`、`info.html`、`modules/hidpad.so` 及网页手柄的 `remote.html`、`remote.js`、`keyboard_mapping.js`、`remote_input.lua`。

### 网页手柄

从连接管理进入「网页手柄」，或打开 `http://设备IP/hidpad/remote/`。接管后，触屏或键盘可向 `ble-main` 发送 16 个数字按键，模拟轴和扳机归零。键盘映射保存在当前浏览器。退出、页面失焦或心跳中断约 3 秒后恢复实体输入。其他页面可主动接管，请在可信局域网使用。功能移植自[游侠173的网页手柄](https://github.com/youxia173/youxia173-holocubic-apps/tree/f0f3ff63ee2677d8e950a8f004db093bc35a03ef/hidpad)。

## English

Version 2.0.1 adds a touch and keyboard web gamepad with custom key bindings, automatic release on disconnect and back links on both control pages.

Put the controller in pairing mode and press Scan. On compatible S3 firmware 1.220 or later, manual discovery runs two passes. Each pass scans BLE actively for 3 seconds, waits 0.2 seconds, then scans Classic for 4 seconds and looks up new names. Allow about 14.4 seconds plus name lookups. Results appear as they arrive. You can connect or stop at any time. Older firmware scans BLE only.

Version 1.3.5 raises the input worker priority from 2 to 6 so it can process reports while the store is loading.

Version 1.3.6 uses a fixed 20 ms Classic polling interval. The web page displays this value. Saved settings cannot override it.

Version 2.0.0 tries the last eligible controller first, then other eligible BLE controllers, then a newly discovered Classic Xbox. Only Xbox controllers connect automatically over Classic Bluetooth. Select PS4 and PS5 manually. Manual scans leave the choice to you. Disconnecting manually pauses reconnection.

Each background pass scans BLE passively for 2 seconds, pauses for 0.5 seconds and scans Classic for 3 seconds before selecting a controller. After an unexpected disconnection, retry delays are 3, 9 and 15 seconds. Subsequent passes start about 30 seconds apart. For controllers that return a name only during active scans, use manual selection the first time.

Classic Xbox, DualShock 4 and DualSense basic controls are experimental. Press a button after pairing. The driver waits for both HID channels and a valid input report. Keys are cached in RAM, so you may need to pair again after a reboot or a transport switch.

1.1.1 restores auto-connect fallback when the preferred controller is absent.
Q34/Q36 proactive reconnection on missing input notifications is temporarily disabled;
the cause of all-zero scan addresses is still under investigation.

A persistent Bluetooth controller service for Holo / Cubic Lua. It connects one controller and publishes normalized buttons, dual sticks and triggers to the `controller` source `ble-main` for games and other apps.

The `/hidpad/` page provides scanning, connection, auto-connect (on by default), calibration, deadzone and button mapping. It supports Simplified Chinese, Traditional Chinese, English and Japanese. The default language comes from `language` / `locale` / `lang` in `/sd/settings.json`, falling back to `/sd/apps/settings.json`. A page-level language selector is also available.

### Architecture

```text
BLE / Classic Bluetooth controller → hidpad.so → main.lua → controller / ble-main → apps
                                ↕
                            Web / IPC
```

| File | Responsibility |
| --- | --- |
| [hidpad_module.c](src/main/hidpad_module.c) | BLE discovery, pairing, GATT subscriptions, connection state machine and vendor protocols |
| [classic_pad.inc](src/main/classic_pad.inc) / [classic_reports.inc](src/main/classic_reports.inc) | Classic transport and input decoding |
| [hid_report_parser.c](src/main/hid_report_parser.c) | HID Report Map parsing and standard input decoding |
| [main.lua](package/main.lua) | Settings, calibration, mapping, input publication, Web API and `ble-controller` IPC |
| [main.html](package/main.html) / [info.html](package/info.html) | Control page / user instructions |
| [tests](src/tests) | Focused parser, state-machine and Web/Lua checks |

On firmware with event callbacks, a dedicated worker serializes BLE operations. Web commands distinguish acceptance from completion. Fast input updates are separate from on-demand diagnostics at `/hidpad/api/diagnostics`.

### Implemented controller support

| Controller / mode | Implementation |
| --- | --- |
| Xbox BLE | Main buttons, sticks and LT/RT; includes Elite 2 basic input, without paddles or rumble |
| Q34 / Q34U / Q36 | HID descriptors and selected ShanWan 10-byte reports; no-input proactive reconnection temporarily disabled |
| Flydigi BLE HID / Android smart mode | Includes APEX 5 vendor initialization and input reports |
| Xbox Classic Bluetooth | 3.x and 4.8 reports, including independent Guide and 4.8 View inputs |
| PS4 DualShock 4 and PS5 DualSense | Shared basic and device-specific extended reports for buttons, sticks and triggers |
| Generic BLE HID controllers | Report Map-based D-pad, button, stick and trigger decoding |

This describes implemented protocols, not verified support for every model from a brand. USB and 2.4 GHz receivers are unsupported. **Q37 Pro D mode and GameSir Cyclone 2 remain unverified.** Recognizing a device name does not establish input compatibility.

### Adding a controller

1. **Identify the transport.** Record the model, firmware, mode and advertised name. Confirm BLE is available in that mode. Capture GATT services, characteristics, CCCDs, the Report Map and real button/stick reports.
2. **Reuse standard decoding first.** Add evidence-based detection to the name checks, `score_advertisement()` and profile selection in `hidpad_module.c`. Handle standard HID field issues in `hid_report_parser.c`. Do not assign the Xbox or Q36 profile solely from a brand name.
3. **Add vendor handling only when required.** Keep handshakes, subscriptions and custom decoding in `hidpad_module.c`, scoped to the verified model/mode. Discover actual CCCDs and reuse the worker, connection state machine and normalized input structure instead of adding another reconnect loop.
4. **Test and document.** Add parser cases using captured reports. Check buttons, sticks, triggers, repeated connections, manual disconnect, unexpected link loss and auto-connect settings. Document the tested model, mode and limitations in the support table.

### Build and deploy

The module requires the host's `module_abi.h`. For native S3 builds, run [build-s3-module.ps1](tools/build-s3-module.ps1) with `-Compiler` (the full path to `xtensa-esp32s3-elf-gcc.exe`) and `-ModuleAbiDir` (the ABI header directory). It builds only the module and updates `package/modules/hidpad.so`. Other chip targets require their matching toolchain and host ABI; prebuilt `.so` files are not interchangeable.

Deploy the contents of `package/` to `/sd/apps/hidpad/`, preserve the device's `config.json`, and restart the HID Pad service. The runtime package contains `app.info`, `main.lua`, `main.html`, `info.html`, `modules/hidpad.so`, `remote.html`, `remote.js`, `keyboard_mapping.js` and `remote_input.lua`. Open `/hidpad/remote/` on a trusted LAN to control `ble-main` with a touchscreen or keyboard. Physical input resumes on release, focus loss or three seconds without a heartbeat.
