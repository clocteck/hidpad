# HID Pad Service 2.0.0 / Module 2.0.3

## 本次更新

- 模块 2.0.2 支持手动选择经典蓝牙的 `Pro Controller`。在加密并建立 HID 双通道后，先给手柄 600 ms 自行上报。若没有有效输入，`switch_pro.inc` 通过 Interrupt 请求设备信息、设置 `0x30` 模式和玩家灯。确认模式但未收到输入时，继续发送 IMU 和震动使能指令，马达参数保持静止。仍无输入时尝试主动读状态、补齐长度的模式指令及 `0x3F` 模式。初始化沿用 10 秒首包超时。
- 普通 `0x21` 命令应答不能使会话就绪。主动查询同一子命令，且应答的按键或摇杆区域发生变化后才使用轮询输入。一次只等待一条查询，回复后至少间隔 20 ms。出现 `0x30` 或 `0x3F` 主动上报时立即停止查询。轮询已就绪后连续 1.5 秒没有回复则断开并清空按键。
- `classic_reports.inc` 解析 `0x30` 的 12 位双摇杆和 `0x3F` 的 16 位双摇杆。按实体位置映射，任天堂 B/A/Y/X 对应 HID Pad A/B/X/Y。ZL、ZR 对应数字 LT、RT，减号、加号、截图对应 View、Menu、Share。
- `/hidpad/api/diagnostics` 的 `driver_version` 为模块版本。`switch_tx_count` 记录成功入队的子命令数，`switch_tx_status` 为最近发送结果，`switch_last_cmd`、`switch_last_reply`、`switch_last_ack` 分别记录最近发送的命令、匹配的回复命令和应答字节。`switch_mode_ack` 是已确认的模式号，0 表示尚未确认。`switch_queries_rx` 统计匹配的状态查询应答，`switch_sample` 记录最近一次查询的按键和摇杆区域。
- 报告格式参考 [Switch 蓝牙 HID 笔记](https://github.com/dekuNukem/Nintendo_Switch_Reverse_Engineering/blob/master/bluetooth_hid_notes.md) 和 [Bluepad32 Switch 解析器](https://github.com/ricardoquesada/bluepad32/blob/main/src/components/bluepad32/parser/uni_hid_parser_switch.c)。
- 启明星 2 的 Switch 模式需要主固件支持 DM3 接收和短间隔 Sniff 协商。原版 1.221 拒收 DM3，单独修复 DM3 后能读到握手应答里的摇杆值，但按键和扳机仍为零。支持 Sniff 的 1.221 测试版能主动收到 `0x3F`。主固件的 `bt_crc_errors` 还包括无法解码的载荷。
- 2.0.3 可在 `set_config` 中按手柄地址设置 `switch_report_modes`，值为 48（完整）、63（简单）或 0（取消指定）。每次连接只请求一次，也可连接中切换。`switch_simple_order` 和 `switch_full_order` 按地址分别校正两种格式的面键。四个字符按基础解析得到的 A、B、X、Y 顺序指定目标按键，例如 `YXBA`。校正在通用按键映射之前生效，不影响其他手柄。
- 启明星 2 实测使用完整报告 48 和 `switch_full_order` 的 `BAYX`。首次连接收到简单报告后切换到完整报告，实测面键、十字键、双摇杆及 LT/RT 可用。简单报告中十字键采样始终处于中立位。配置按完整经典蓝牙地址保存，地址改变后需重新配置。

- 2.0.0 自动连接优先级为上次就绪的可自动连接手柄、其他符合条件的 BLE 手柄、新发现的经典 Xbox。经典蓝牙只自动连接 Xbox。保存过的 PS4、PS5 仍须手动连接，手动扫描不触发自动选择。
- 自动搜索每轮 BLE 被动扫描 2 秒，非阻塞等待 500 ms，再搜索经典蓝牙 3 秒。取名完成后统一选择。断开后按 3、9、15 秒等待，随后约每 30 秒启动一轮，取名耗时包含在周期内。

- 经典蓝牙固定使用 20 ms 低功耗档。`classic_interval_ms` 是只读值，加载时忽略旧配置的同名字段，`set_config` 拒绝写入。`/hidpad/api/diagnostics` 的 `bt_acl_interval_us` 显示实际间隔，`bt_input_reports` 统计可解码的输入报告。

- 服务通过 `sys.version()` 读取固件版本。只有 1.220 及以上版本才在首次启动时解析可选经典蓝牙接口。版本未知、过低或接口缺失时使用 BLE。
- 网页的 scan_devices 命令指定 transport 为 both，设备主动搜索两轮。每轮 BLE 3 秒，协议间隔 200 ms，经典蓝牙 4 秒，查名后继续。合并两轮的列表，以协议和地址区分设备。支持独立取名时，第二轮跳过已取得名称的设备。没有经典接口的固件只扫描 BLE。
- `GET /hidpad/api/devices` 提供当前轮次的累计列表，最多 16 个 BLE 和 6 个经典蓝牙条目。网页每 400 ms 增量更新，显示地址末四位。`connect_device` 传入完整 `address` 和 `transport`，可中途选择或通过 `disconnect` 停止扫描。
- `classic_pad.inc` 负责扫描、ACL、加密配对、HID Control 和 Interrupt 建链。`classic_reports.inc` 解析 PS4 / PS5 共用的短报告 `0x01`、PS4 扩展报告 `0x11`、PS5 扩展报告 `0x31`，以及含 HIDP 头的 17 / 18 字节 Xbox `0x01` 和独立 Home `0x02`。Xbox 4.8 的 AC Back 映射到 View。只用短报告的两种 PS 手柄可能显示同一个通用名称。协议可解析，真机兼容性待验证。
- 协议参考 [Bluepad32 Xbox](https://github.com/ricardoquesada/bluepad32/blob/main/src/components/bluepad32/parser/uni_hid_parser_xboxone.c)、[SDL DualSense](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_ps5.c) 和 [Linux hid-playstation](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)。模块仍使用固件的 BLE 与经典蓝牙 Host。
- 经典蓝牙要求固件支持加密及 `MODULE_BT_CAP_RAM_BONDS`。主固件只在 PSRAM 中缓存最多 8 条密钥，重启清空。首选地址用于寻呼，地址变化时需要重新扫描。
- 开机 10 秒内后台只搜 BLE，给 Wi-Fi 留出启动时间。普通双扫结束后从当轮结果选择。经典 Xbox 优先使用记住的地址或唯一同名项。没有优先项时，先选符合条件的 BLE 手柄，最后才尝试唯一的经典 Xbox。多个 Xbox 无法区分时请手动选择。显式 rescan 仍可按保存的 Xbox 地址尝试直连。
- 连接时若名称仍是 BT 或 BT HID，通用手柄在 HID 双通道打开时通过加密链路补查名称，识别出 Pro Controller 后启动初始化。查询失败不阻塞其他手柄的输入。
- 对端完成加密并收到可解码报告后才置 ready，此时由 Lua 保存地址。未知格式可通过 `/hidpad/api/diagnostics` 查看报告前缀、通道和时隙统计。交互式 PIN 和数字确认暂不支持。
- src/tests/classic_pad_test.c 包含原 BLE 状态机测试，再用模拟事件验证切换、配对、双通道和按键。编译测试时同时链接 hid_report_parser.c，并将主固件 src/dynmod 加到头文件路径。

- 1.1.1 恢复自动连接回退：优先连接已保存地址；未发现该地址时，仍可自动连接
  名称匹配 Xbox、Q34/Q36 或 Flydigi 的手柄。保存地址不再限制其他候选。
- 1.1.1 暂时关闭 Q34/Q36 在 2.5 秒无输入通知后主动断线恢复的逻辑
  （`HIDPAD_ENABLE_NOTIFY_RECONNECT=0`）。真机观察到连接可保持，但全零扫描地址
  的根因和按键输入仍待进一步验证；此开关不影响意外掉线后的普通自动连接。
- Web 页面拆为 `package/main.html`，支持简中、繁中、英文、日文；默认读取
  `/sd/settings.json`，不存在有效语言字段时回退 `/sd/apps/settings.json`。
  接受 `language`、`locale`、`lang` 字段。右上角语言选择仅保存在浏览器。
- `config.json` 的 `auto_connect` 默认开启，关闭后仍可手动连接。
  手动断开暂停重连，意外掉线才按策略重连。
- 扫描使用独立状态，不覆盖配对、发现或订阅阶段；只有输入初始化完成才 `ready`。
- C 命令返回 `true, command_id`；Web/IPC 状态提供 `command_id`、`command_kind`、
  `command_status`、`command_error`。`pending` 表示已接收，`succeeded`/`failed`
  才是完成结果。首选设备在连接就绪时保存，忘记设备在执行成功后保存。
- 报告十六进制及详细统计移至 `GET /hidpad/api/diagnostics`（或模块 `diagnostics()`），
  普通输入更新不再格式化或编码这些数据。重新连接成功会清除上次连接错误；SD
  配置写入错误单独保留。
- 未连接且未扫描时 worker 最长等待 1000ms；命令通过信号量立即唤醒。经典蓝牙链路轮询、worker 等待和 Lua 读入间隔均为 20 ms。BLE 输入就绪后等待 10 ms，扫描为 20 ms。
- 复用原有 6 KB worker 栈，扫描列表、经典蓝牙事件缓冲与 HID 解析器存放在 PSRAM。

部署需同时更新 `main.lua`、`main.html`、`modules/hidpad.so` 及应用元数据；保留
设备现有 `config.json`。本地预览运行 `node tools/preview-server.cjs`，仅提供模拟数据。

原生 S3 模块构建脚本为 `tools/build-s3-module.ps1`，参数 `-Compiler` 指向
`xtensa-esp32s3-elf-gcc.exe`，`-ModuleAbiDir` 指向宿主 `module_abi.h` 所在目录。
只构建动态模块，不编译宿主固件。

定向检查：`src/tests/hidpad_state_test.c` 使用模拟 BLE 事件检查真实 C 状态机；
`src/tests/service_state_test.py` 使用 Lua 5.4（lupa）检查持久化与错误恢复；
`node src/tests/web_state_test.cjs` 检查页面异步结果及旧错误清除。

`hidpad` 是 Cubic Lua 的常驻蓝牙手柄服务。`hidpad.so` 负责扫描、连接、配对、
GATT 发现、CCCD 订阅和输入报告解码；`main.lua` 负责校准、按键映射、Web/IPC
管理，并把标准化状态发布到 `controller` source `ble-main`。

当前包含 Xbox BLE、Q34/Q34U、Q36/ShanWan、标准 BLE HID 和飞智
BLE HID/Android 智连模式的兼容链路。

## 基本原则

- 由原生模块独占一个 BLE 或经典蓝牙会话，两者互斥。
- CCCD 始终通过 descriptor discovery 查找 `0x2902`，不猜测 `value_handle + 1`。
- 手动扫描只更新设备列表；连接就绪后保存首选地址，自动扫描优先连接它，
  未发现时可连接其他名称匹配的受支持手柄。
- 驱动把所有协议统一为按键位图、双摇杆和 LT/RT，Lua 层再应用死区、校准和映射。

## 兼容总览

| 手柄 | 识别条件 | 连接和订阅 | 解码 |
| --- | --- | --- | --- |
| Xbox BLE | 名称包含 `Xbox`，或 Microsoft company/appearance | 发现 `0x1812`，订阅所有可通知的输入特征 `0x2A4D` | Xbox 16 字节基础报告 |
| Q34/Q34U | 名称包含 `Q34` 或 `ShanWan` | 订阅所有 Input Report CCCD，可 READ 轮询兜底 | Report Map 或 Q34U 10 字节报告 |
| Q36 | 名称包含 `Q36` 或 `ShanWan` | 与 Q34 相同；1.1.1 暂停无输入主动重连 | Q36 Report Map 语义或 ShanWan 10 字节报告 |
| 飞智 BLE HID/智连 | 名称包含 `Flydigi` | HOGP 后枚举非标准服务，订阅全部 Notify/Indicate，通过 NUS RX 初始化 | 智连 14/20 字节报告，并兼容飞智 V2 |
| 其它标准 BLE HID | 广播 `0x1812` 并具有手柄名称/appearance | 标准 HOGP，订阅所有 Input Report | 按 Report Map 通用解码 |

## Xbox BLE

Xbox 使用独立 `xbox` profile。完成连接和配对后，驱动发现 HID Service
`0x1812`、Report `0x2A4D` 及其 CCCD，订阅所有可通知的 Input Report，避免第一路静默时收不到按键。Xbox 不使用通用 HID 的 Input READ 轮询、
Control Point 保活或 Q34/Q36 无通知重连。

普通 Xbox BLE 主报告为 16 字节。Xbox Elite Wireless Controller Series 2 的前
16 字节具有相同布局，驱动忽略后续 Elite 元数据，因此支持主要按键、摇杆和
LT/RT，不支持拨片、Profile 元数据和震动输出。第一代 Xbox Elite 没有
Bluetooth/BLE，无法由本驱动连接。

## Q34 / Q34U

Q34 通过广播名识别，即使广播没有 `0x1812` 也会尝试连接。配对后依次用
16-bit `1812` 和完整 Bluetooth Base UUID
`00001812-0000-1000-8000-00805f9b34fb` 发现 HID Service。然后读取
Report Map `0x2A4B`、Report Reference `0x2908`，并给每个带 Notify/Indicate 的
Input Report `0x2A4D` 写入实际发现的 CCCD。

`GamepadSpace-Q34U` 及部分 ShanWan 模式提供键盘型 Report Map，但实际手柄输入
是 10 字节定长报告。专用解码将前 4 字节解析为双摇杆，第 8、9 字节解析为
LT/RT。具有 READ 属性的 Input Report 在收到该路首条 Notify 前会被低频读取；
第一次 READ 只建立缓存基线，之后的变化才作为输入。

## Q36

Q36 与 Q34 共用 `q36-hid` profile 及上述连接/订阅链路。标准输入以
Report Map 决定字段位置、位宽和 logical range，并保留 Q36 语义：

- Hat Switch 声明为 `1..8` 时，分别是上、右上、右、右下、下、左下、左、左上；
  声明为 `0..7` 时改为 `0=上、7=左上`；
- Button Usage `1/2/4/5` 映射 `A/B/X/Y`，`7/8` 映射 `LB/RB`；
- Button Usage `9/10` 映射数字 `LT/RT`，`11/12/13/14` 映射
  `View/Menu/Home/Share`；
- `X/Y/Z/Rx/Ry/Rz` 按 Report Map 范围归一化，Report ID `3` 的 Consumer Control
  与普通手柄状态合并。

`Q36 for Android`/ShanWan 的键盘型 Map 同样可使用 10 字节专用解码。
Q34/Q36 原有的无输入恢复会在 CCCD 写入成功但 2.5 秒内未收到通知时，最多主动
断开并重连一次。1.1.1 暂时通过 `HIDPAD_ENABLE_NOTIFY_RECONNECT=0` 关闭此路径，
以排查断线后扫描地址全零的问题；不会因缺少输入通知主动断开连接。

## 飞智 BLE HID / Android 智连

这条链路面向飞智 HID/安卓智连模式，不依赖 XInput。已验证的 APEX 5 在
XInput 模式下本来就不提供 BLE。智连模式的标准 `0x1812` Report Map 可能只描述
Touch Screen Digitizer；驱动不会把触摸坐标解析成摇杆，而是继续发现厂商服务。

厂商服务发现依次尝试旧飞智服务 `0x1204`、Nordic UART Service
`6e400001-b5a3-f393-e0a9-e50e24dcca9e`，最后枚举全部非标准 Primary Service。
对每个服务，驱动发现所有带 Notify/Indicate 的特征和它们的 CCCD，并串行订阅。
APEX 5 实测会订阅：

- NUS TX `6e400003-b5a3-f393-e0a9-e50e24dcca9e`；
- Telink/OTA 服务 `00010203-0405-0607-0809-0a0b0c0d1912` 下的特征
  `00010203-0405-0607-0809-0a0b0c0d2b12`。

写通道优先使用 NUS RX `6e400002-b5a3-f393-e0a9-e50e24dcca9e`。初始化序列为：

1. 写 `BA C0 00 00`，等待 `AC C0` 设备信息响应；
2. 写 `A5 01 00 00`，查询 switch-chip 版本；
3. 写 `A5 A0 00 00`，等待 `A5 A0` UUID 响应；
4. 写 20 字节 GATT-only 命令 `41 02 00 ... 00 43`，开启物理按键原始通知。

智连输入支持 14 字节旧包和以 `FE 00` 结尾的 20 字节包：字节 `0..3`
是双摇杆，`4..5` 是按键位图，`6..7` 是 LT/RT，Home 位于字节 8 的
bit 3。同时保留以 `5A A5 EF` 开头的飞智 V2 USB/接收器报告解码。

其它飞智型号如果复用上述 NUS 握手和智连报告，可以直接兼容；如果服务 UUID、
初始化命令或输入帧不同，则需要继续按型号添加协议适配。

## 通用 BLE HID

通用 `hid` profile 在配对后交换 MTU，将 Protocol Mode `0x2A4E` 设为
Report Protocol，再发现 Report Map `0x2A4B`、Input Report `0x2A4D`、
Report Reference `0x2908` 和 CCCD。GATT Read Long 可分片读取最多 512 字节的
Report Map，通用解码支持方向帽、独立 D-pad、按键、双摇杆和扣机。

如发现 HID Control Point `0x2A4C`，就绪时只发一次 Exit Suspend（值 `1`）；
否则低频读取可读 Input Report 作为不主动通知设备的兜底。通用 HID 每个 CCCD
只写一次，不会把“手柄静止”视为订阅失败。

## 运行和接口

1. `autostart_service=true` 由应用管理器常驻拉起 Service。
2. Lua 加载 /sd/apps/hidpad/modules/hidpad.so，调用 start(3000, allow_classic)。固件版本低于 1.220 或未知时仅加载 BLE 接口。
3. `.so` 按首选设备的协议连接，完成 BLE GATT 初始化或经典蓝牙双通道建链。
4. 原始报告解码后，Lua 应用校准和映射，再发布到 `ble-main`。
5. RetroGo 通过 `controller.state("ble-main")` 或 `controller.on("ble-main", ...)` 获取输入。

WebUI 路由默认为 `/hidpad/`，提供连接状态、设备选择、实时输入、摇杆/扣机校准、
死区和 16 个标准按键的映射。主要路由是：

- `GET /hidpad/api/state`：完整状态和配置；
- `GET /hidpad/api/input`：精简实时输入；
- `GET /hidpad/api/devices`：扫描设备列表；
- `POST /hidpad/api/command`：启用、扫描、连接、断开、配对、校准和映射命令。

IPC endpoint 为 `ble-controller`，支持 `status`、`enable`、`disable`、`rescan`、
`scan_devices`、`connect_device`、`disconnect`、`pair`、`calibration_start`、
`calibration_save`、`calibration_cancel`、`set_mapping`、`set_config` 和
`restore_defaults`。配置保存到 `/sd/apps/hidpad/config.json`。

## 任务和内存

新固件提供 `runtime.event_post` 时，`.so` 创建绑定 CPU0、优先级为 6、使用 6KB PSRAM 栈的
`hidpad_worker`，由它串行处理 BLE 和经典蓝牙事件。驱动状态、BLE 事件缓冲、扫描结果和 Report Map 均放在 PSRAM。
Lua 状态读取通过模块 mutex 与 worker 隔离。

驱动跳过完全重复的短报告，并将多 Report ID 的按键、Consumer Control、摇杆和扣机
按有效字段合并。公开状态没有变化时，不会重复调用 `controller.publish`。

## 构建和部署

只构建动态模块，不需要重新编译 Cubic Lua 固件：

```powershell
$pio = Join-Path $env:USERPROFILE ".platformio"
$env:IDF_PATH = Join-Path $pio "packages\framework-espidf"
$env:PATH = (Join-Path $pio "packages\tool-cmake\bin") + ";" +
            (Join-Path $pio "packages\tool-ninja") + ";" +
            (Join-Path $pio "packages\toolchain-xtensa-esp-elf\bin") + ";" +
            (Join-Path $pio "penv\Scripts") + ";" + $env:PATH

cmake --build E:\cubicsrc\APPS\hidpad_build --target so
```

产物会复制到 `package/modules/hidpad.so`。部署时将 `package/` 的内容上传到
`/sd/apps/hidpad/`，不要把 `src/` 部署到设备。

Parser 回归测试位于 `src/tests/hid_report_parser_test.c`，覆盖通用 Report Map、长
Report Map、Digitizer 排除、通用扳机报告和独立 D-pad Usage。

设备资料：[HoloCubic 平台介绍](https://clocteck.com/pages/holocubic) · [ClocTeck 官网](https://clocteck.com/)
