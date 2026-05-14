# T5 BLE Central LCD Telemetry

这个应用把 Tuya T5AI 开发板作为 BLE Central 主机，连接 CH32V208 从机 `CityU_49C3`，订阅从机的 UART Notify 特征，并把收到的遥测 CSV 数据解析后显示在 T5-BOARD-35565 LCD 屏幕上。

## 硬件与角色

- 主机：Tuya T5AI / TUYA_T5AI_BOARD + 35565 LCD
- 从机：`CH32V208_BLE_UART_workspacePCB2`
- 从机广播名：`CityU_49C3`
- 主机应用路径：`apps/pet_ble_central_lcd`

## BLE 协议

CH32V208 从机使用 16-bit GATT UUID：

- Service：`0xFFF0`
- TX / Notify：`0xFFF1`
- RX / Write：`0xFFF2`

从机通过 `0xFFF1` 发送 ASCII CSV，形如：

```text
$DC3262A049C3,000000000000000,E0.0000000,N0.0000000,-0.35,1.42,-10.14,0.09,0.01,-0.00,172.18,1.99,-17.73,3.951,0.0200,0.0323*
```

字段包含 MAC、GPS 时间、经纬度、加速度、陀螺仪、欧拉角和电压。因为单条 CSV 会被 ATT MTU 分片，主机端按 `$` 开始、`\n` 结束进行拼包，再解析并刷新 LCD。

## 做了哪些关键修改

### 新增 T5 主机应用

新增目录：

```text
apps/pet_ble_central_lcd/
├── CMakeLists.txt
├── Kconfig
├── app_default.config
└── src/tuya_app_main.c
```

应用完成：

- 初始化 35565 LCD 和 LVGL。
- 初始化 BLE Central。
- 扫描 `CityU_49C3`，如果名字暂时拿不到，也会记录广播中的 `0xFFE0`。
- 连接后发现 `0xFFF0/0xFFF1/0xFFF2`。
- 开启 Notify，并接收 `0xFFF1` 数据。
- 拼接 CSV 分片，解析后显示到 LCD。
- LCD 底部显示扫描诊断：状态、扫描包计数、最后看到的名字、RSSI、连接错误等。

### 修复 TuyaOpen BLE Central 底层

修改文件：

- `src/tal_bluetooth/CMakeLists.txt`
- `src/tal_bluetooth/src/tal_bluetooth.c`
- `src/tal_bluetooth/nimble/tkl_bluetooth.c`
- `src/tal_bluetooth/nimble/host/ble_att.c`

修复点：

- 通过 `CONFIG_ENABLE_BLE_CENTRAL=y` 编译打开 `TY_HS_BLE_ROLE_CENTRAL=1`。
- TAL discovery 支持 CH32V208 的 `0xFFF0/0xFFF1/0xFFF2`。
- 修复 Central 连接地址字节序，避免 GAP connect 超时。
- 修复连接超时参数过小的问题。
- 修复 characteristic discovery 未递增 `char_num` 的问题。
- 修复 Central 收到 `0x1B` Handle Value Notification 时未处理的问题。
- 将 NimBLE Notify 数据上抛为 `TAL_BLE_EVT_NOTIFY_RX`。

## 构建与烧录

从 TuyaOpen 根目录执行：

```bash
. ./export.sh
cd apps/pet_ble_central_lcd
tos.py clean -f
tos.py build
tos.py flash -p /dev/cu.usbmodem5AAE1672661
```

本项目使用的关键配置在 `app_default.config`：

```text
CONFIG_BOARD_CHOICE_T5AI=y
CONFIG_TUYA_T5AI_BOARD_EX_MODULE_35565LCD=y
CONFIG_ENABLE_BLUETOOTH=y
CONFIG_ENABLE_NIMBLE=y
CONFIG_ENABLE_BLE_CENTRAL=y
CONFIG_ENABLE_LIBLVGL=y
CONFIG_LVGL_ENABLE_TOUCH=y
```

构建产物：

```text
apps/pet_ble_central_lcd/.build/bin/pet_ble_central_lcd_QIO_1.0.0.bin
apps/pet_ble_central_lcd/dist/pet_ble_central_lcd_1.0.0/
```

## 验证结果

串口日志已经验证：

- 成功扫描到从机。
- 成功连接 BLE。
- 成功发现服务 `0xFFF0`。
- 成功发现特征 `0xFFF1` 和 `0xFFF2`。
- 成功收到 Notify。
- 成功拼接并解析 telemetry。

关键日志示例：

```text
Found UUID_FFE0, RSSI=-69, connecting...
BLE_GAP_EVENT_CONNECT(0x00), handle = 0x01, Role(2)
Discovery Service, Service(0xfff0)
Discovery Characteristics, Value Handle = 0x0023, UUID Value = 0xfff1
Discovery Characteristics, Value Handle = 0x0026, UUID Value = 0xfff2
receive notify ok, handle = 0x0023, len = 20
Telemetry #1915: $DC3262A049C3,000000000000000,E0.0000000,N0.0000000,...
```

## LCD 显示说明

屏幕上会显示：

- 顶部：BLE 当前状态。
- 中部：解析后的遥测数据。
- 底部：扫描和连接诊断信息。

如果没有显示数据，先看底部诊断：

- `Scan` 不增加：BLE 扫描未启动或底层栈异常。
- `Named` 为 0：没有拿到 Local Name，可能只收到广告包没收到 scan response。
- `UUID` 增加但不连接：广播 UUID 命中但名字没命中，检查从机是否确实叫 `CityU_49C3`。
- `Connect failed`：GAP 连接或 GATT discovery 阶段失败。
- `Connected W:xxxx N:xxxx` 但无 telemetry：Notify/CCCD 或从机发送周期需要继续检查。

