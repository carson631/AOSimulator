# AOSimulator — 光照采集模拟器（TCP / MQTT / Modbus / UDP）

没有硬件时，用它模拟 STM32 光照采集，联调/压测上位机 AOMonitor。**一个图形界面集成六种工作模式**，也可命令行无界面跑 MQTT 农场、Modbus 从站、UDP 多通道或多端口推流。

![运行中](docs/ui-running.png)

## 下载即用（Windows x64 免安装）

| 版本 | 内容 | 链接 |
|---|---|---|
| **v1.1.0**（最新） | 五种模式 + Modbus 从站默认端口按链路分流 + 波形默认正弦 | [AOSimulator-1.1.0-win64.zip](https://github.com/carson631/AOSimulator/releases/latest) |
| v1.0.0 | 首个可运行版本（TCP 推流 + MQTT 农场） | [releases](https://github.com/carson631/AOSimulator/releases) |

解压后双击 `AOSimulator.exe` 即可，Qt 运行库已随包。

## 图形界面的六种模式

顶部「工作模式」下拉切换，切模式前需先停止当前模式：

| 模式 | 角色 | 对应上位机配置 | 用途 |
|---|---|---|---|
| 1 · TCP 推流（Modbus RTU 帧） | 从站**主动推** | 数据源 TCP + 链路 RTU，**不必点轮询** | 看实时波形；最省事 |
| 2 · MQTT 设备农场 | N 台设备连 broker | AOMonitor 网关卡片订阅 / `mosquitto_sub` | 多设备并发、LWT、离线补发 |
| 3 · Modbus RTU 从站 | 被动应答（RTU over TCP，**默认端口 9502**） | 数据源 TCP + 链路 RTU，**要点轮询** | 测主站轮询/超时重发 |
| 4 · Modbus TCP 从站 | 被动应答（MBAP，**默认端口 9503**） | 数据源 TCP + 链路 TCP/MBAP，**要点轮询** | 测标准 Modbus TCP |
| 5 · UDP 多通道推流 | 8 通道**主动推** UDP | AOMonitor「UDP多通道」+ 卡片点启动 | 多通道并发、过滤/加工/入库 |
| 6 · UDP 多端口推流 | N 端口（默认 9001~9010）**各 1 通道** | AOMonitor「UDP多端口」+ 卡片点启动 | 一端口一路的并发采集，10 路波形 |

模式 3/4 共用同一个参数面板，**监听端口随模式自动切**（RTU→9502、MBAP→9503），手填过的端口不会被覆盖。
启动时想直接落到某个模式，用 `--mode N`（1~6，配合 `--autostart` 可脚本化跑起来）。

模式 1 与模式 3/4 的区别：**推流不用轮询，从站必须轮询**。之前截图里「全是异常和坏帧」的根因就是拿老 ASCII 推流接到了 Modbus 解析器——现在推流也发 Modbus 帧，两种都对得上。

![模式 3 · Modbus RTU 从站](docs/ui-modbus-rtu.png)

> 上图为 `AOSimulator.exe --mode 3 --autostart`：模式选 3、监听端口自动落在 **9502**、波形默认正弦，启动后日志里明确打印 `从站已启动 0.0.0.0:9502 · slave=1 · 寄存器 0 = AO · RTU over TCP`。切到模式 4 端口会自动变 9503。

## 协议（TCP 推流模式）

Modbus RTU `03` 读保持寄存器**响应帧**，7 字节，CRC16(0xA001)：

```
| 从站地址 | 0x03 | 0x02 | AO高 | AO低 | CRC低 | CRC高 |
例：01 03 02 08 00 BF 84       （AO=2048）
```

- 从站地址默认 1（界面可改 1~247）
- 默认 200ms 一帧（可调 10~5000ms）
- TCP 服务端，默认监听 `127.0.0.1:9000`（只绑本机，免防火墙弹窗）
- 用 `ModbusRtuParser::buildReadResponse` 组帧，与 AOMonitor 解析端 CRC 逐位一致

## 波形模式

三个面板（TCP 推流 / Modbus 从站 / UDP 推流）各有一个波形下拉，**默认都是正弦**——打开就有曲线看，不用先改成恒值。

| 模式 | 行为 | 用途 |
|---|---|---|
| 恒值 2048 | 固定 2048 | 验证帧格式与计数 |
| 正弦（默认） | 2048±2047，10 秒周期 | 模拟昼夜光照，肉眼看曲线 |
| 阶跃 | 每 5 秒在 500/3500 跳变 | 模拟开关灯，验证跳变处理 |
| 正弦+噪声 | 正弦 ±100 随机抖动 | 验证滤波/降采样 |

## 坏帧注入模式（TCP 推流模式）

| 模式 | 行为 | 考察解析器什么 |
|---|---|---|
| 半包 | 7 字节帧拆两次写（前 3 + 后 4），间隔 50ms | 半包缓冲、等下一批数据 |
| 粘包 | 攒 3 帧（21 字节）一次性写出 | 一包多帧切分 |
| 垃圾前缀 | 每帧前混 5 字节垃圾 | 失步后重新同步 |
| 坏 CRC 帧 | 正常帧末字节翻转，CRC 必错 | CRC 失败静默丢弃，不显示脏数据 |

## 命令行（无界面）

GUI 六模式都能点。命令行保留适合脚本化的几种：

```bash
# MQTT 设备农场
./build/AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200
# Modbus RTU over TCP 从站（缺省端口 9502）
./build/AOSimulator.exe --modbus --slave-id 1
# Modbus TCP（MBAP）从站（缺省端口 9503）
./build/AOSimulator.exe --modbus --slave-id 1 --mbap
# UDP 多通道推流（8 通道，100ms 一拍 → AOMonitor 的 9001 端口）
./build/AOSimulator.exe --udp 127.0.0.1:9001 --udp-channels 8 --udp-interval 100
# UDP 多端口推流（每端口 1 通道，默认 9001~9010 → AOMonitor 的「UDP多端口」）
./build/AOSimulator.exe --udp-multi 127.0.0.1:9001 --udp-port-count 10 --udp-interval 100
# GUI 启动即按当前模式开始（默认模式 1 推流）
./build/AOSimulator.exe --autostart
# GUI 直接落到指定模式（1 TCP推流 / 2 MQTT农场 / 3 Modbus RTU从站 / 4 Modbus TCP从站 / 5 UDP多通道 / 6 UDP多端口）
./build/AOSimulator.exe --mode 3
```

`--modbus` 的端口是**可省**的：不写就按链路取默认（RTU 9502 / MBAP 9503），要指定就写数字：

```bash
./build/AOSimulator.exe --modbus                    # RTU over TCP · 9502
./build/AOSimulator.exe --modbus --mbap             # MBAP · 9503
./build/AOSimulator.exe --modbus 9600 --mbap        # MBAP · 9600
```

> 踩坑：`QCommandLineParser` 里带值的选项会**吞掉紧随其后的 token**，`--modbus --mbap` 曾把 `--mbap` 当成端口值，结果从站静悄悄退回 RTU + 9502（日志里看不出报错，只是端口和链路都不对）。现在 `main.cpp` 先把参数规范化（后面不是数字就补成 `--modbus=0`）再交给解析器，三种写法都验过。

## UDP 多通道推流协议（SEQ 二进制）

**SEQ 二进制定长帧 23 字节**（小端序），一拍把所有通道打包进一个 UDP 数据报（默认「合并包」）：

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 2 | magic | `A5 5A` 同步头 |
| 2 | 8 | seq | uint64 全局序号，一拍 N 通道占 seqBase..+N-1 |
| 10 | 8 | ts | uint64 统一时标（毫秒），**同一拍所有通道共享** |
| 18 | 1 | ch | 通道 0~7 |
| 19 | 2 | val | uint16 采样值 0~4095 |
| 21 | 2 | crc | uint16 CRC16-IBM(0xA001)，覆盖前 21 字节 |

- 4 种波形（恒值/正弦/阶跃/噪声），通道间错相，不会齐刷刷同步
- 默认 `127.0.0.1:9001`，100ms 一拍；可切「独立包」（每通道一个数据报）
- seq 全局递增 + 统一 ts：收端据此查丢包乱序、按时标对齐同刻多通道值

AOMonitor 侧接到后：RX 线程 CRC 校验/序号校验 → SPSC 分流 → worker 线程池范围校验/死区/滑动统计 → 按时标对齐 → 8 曲线（X 轴 ts）+ 统计表 → 入库 `multich_log`。

## 构建 / 运行

```bash
export PATH="/d/Qt/6.8.3/mingw_64/bin:/d/Qt/Tools/mingw1310_64/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=D:/Qt/6.8.3/mingw_64
cmake --build build
./build/AOSimulator.exe                 # 界面操作
./build/AOSimulator.exe --autostart     # 启动即监听（脚本化演示用）
```

### 双击运行报「无法定位程序输入点」怎么办

`cmake --build` 的 **POST_BUILD** 会自动跑 `windeployqt`，把 Qt 运行库拷到 exe 旁，正常情况下直接双击 `build\AOSimulator.exe` 即可。

## MQTT 设备农场模式（多设备并发上报）

无界面模式：模拟 N 台设备**各持一条独立 MQTT 连接**直连 broker 并发上报，
每台自带遗嘱（retain），错相启动避免同一瞬间建 N 条连接。
复用 AoMonitor 的手写 MQTT 客户端（`mqttclient.h/.cpp`）+ `devicefarm.h/.cpp` 设备农场。

```bash
# 基本用法：3 台设备，每台 200ms 一帧，轮转发布
./build/AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200

# 遗嘱（LWT）演示：8 秒后设备 1 模拟崩溃（不发 DISCONNECT，broker 代发 offline）
./build/AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --kill-after 8 --kill-index 1
```

Topic 布局：

```
ao/aosim-dev-<i>/light    {"ts":"...","device":"aosim-dev-i","ao":2048}   QoS1
ao/aosim-dev-<i>/status   online / offline（retain；offline 由 broker 遗嘱代发）
```

统计行（5s 一条）：`up n/N` 在线设备数、`published` 已确认（收到 PUBACK）的数据消息数、
`cached` 离线缓存总量、`inflight` 在途未确认帧数。

### 联调三场景（Mosquitto @ Ubuntu VM 192.168.5.50，全部实测）

| 场景 | 操作 | 预期 |
|---|---|---|
| 多设备并发 | `--devices 3` + `mosquitto_sub -t 'ao/#' -v` | 三台错相上报，10 秒 ~127 条全到 |
| 遗嘱检测 | `--kill-after 8 --kill-index 1` | `status: online → offline（broker 代发）→ online（3s 自动重连）` |
| 离线缓存+补发 | 中途 `pkill mosquitto` 再重启 | 停机期 cached 涨到 191；恢复后 3s 内 3 台重连、191→0 排空补发 |
| 数据落库 | `python tools/mqtt_to_db.py --backend sqlite\|mysql` | 订阅 `ao/+/light`，批量写 `light_log`，三设备行数均衡；详见 `MQTT多设备并发测试手顺.md` 场景 4 |

注意：`mosquitto_sub` 输出重定向到文件时是全缓冲，`timeout` 杀进程会丢缓冲——
联调抓日志要加 `stdbuf -oL`，否则会误判"没收到消息"。


如果还是报错，多半是 **PATH 上有别的软件自带的旧版 Qt** 抢先被加载。本机就有实例：
`C:\Program Files\010 Editor` 在系统 PATH 里，自带 **Qt 6.4.3** 的 `Qt6Core.dll`，
而本工程用 **6.8.3**，于是加载时报

```
无法定位程序输入点 _Z11qt_assert_xPKcS0_S0_i 于动态链接库 AOSimulator.exe 上
```

注意 **系统 PATH 永远排在用户 PATH 之前**，改用户 PATH 顺序无效。排查与修复：

```powershell
# 1) 看 exe 旁到底有没有 Qt DLL（正常情况下应该有 8 个）
Get-ChildItem build\*.dll | Select-Object Name

# 2) 看进程实际加载了哪一份 Qt6Core.dll，路径应该是 build\ 下
Get-Process AOSimulator | ForEach-Object { $_.Modules | Where-Object ModuleName -eq 'Qt6Core.dll' }

# 3) 手动补部署
windeployqt --no-translations --no-opengl-sw build\AOSimulator.exe
```


## 测试

13 项 QTest，全部走真实 TCP 环回（不 mock socket——半包/粘包只有在真 socket 上才有意义）：

```bash
export QT_QPA_PLATFORM=offscreen
ctest --test-dir build -V
# 或落盘看逐条结果（本机控制台输出偶发捕获不到）
./build/aosimulator_tests.exe -o ut_result.txt,txt
```

覆盖点：帧格式逐字节、采样值域、连接/断开计数、常量流整除性、半包重组与发送序列一致、粘包突发为 13 字节整数倍且 ≥3 帧、垃圾前缀剥离后恰好 5×帧数、空值帧不产生有效帧、停机后无新数据、UI 冒烟（点击启动→收帧→停止）。

## 覆盖率（gcovr）

```bash
export PATH="/d/Qt/Tools/mingw1310_64/bin:$PATH"
cmake -S . -B build-cov -DCMAKE_PREFIX_PATH=D:/Qt/6.8.3/mingw_64 -DENABLE_COVERAGE=ON -DCMAKE_BUILD_TYPE=Debug -G Ninja
cmake --build build-cov --target aosimulator_tests
(cd build-cov && ctest)
gcovr -r . --object-directory build-cov/CMakeFiles/aosimulator_tests.dir \
      --filter 'simulator' --exclude-throw-branches --exclude-unreachable-branches \
      --html-details docs/coverage/index.html
```

参数含义与坑见 `D:\project\QT\AOMonitor\QTest执行手顺.md` §7（`--exclude-throw-branches` 不加会让分支覆盖率虚低）。

## 设计要点（面试可讲）

1. **SimulatorCore 是纯 QObject，不碰任何 UI** —— 所以能脱离窗口做单元测试，和 AOMonitor 的 FrameParser 同一思路
2. **坏帧注入分两层**：传输层畸形（半包/粘包）与协议层非法（垃圾/空值），前者考缓冲设计，后者考校验逻辑
3. **先移除再 deleteLater**：socket 断开时若先删除后移除，广播循环会命中野指针
4. **下行限流**：`frameSent` 高频信号只刷计数不写日志，10ms 压测下日志列表不会被撑爆

## 扩展：串口回放（真反哺 STM32 测试）

装 [com0com](https://sourceforge.net/projects/com0com/) 建虚拟串口对（如 COM10↔COM11），给 `SimulatorCore` 加一个 `QSerialPort` 后端（复用同一套 `makeFrame`/坏帧逻辑），上位机开 COM11 即可联调——**不插板子就能回归整套解析链路**，还能配合 gcovr 覆盖到坏帧分支。
