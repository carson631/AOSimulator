# MQTT 多设备并发上报 · 测试手顺

> 目标：验证 AOSimulator 设备农场模式——N 台虚拟设备各持一条独立 MQTT 连接直连 broker，
> 错相并发上报光照数据，并核对消息不丢、各设备流量均衡、遗嘱与离线缓存行为正确。
> 环境约定：broker 跑在 Ubuntu VM（192.168.5.50:1883，Mosquitto，匿名）；
> 模拟器跑在 Windows 宿主机（`D:\project\QT\AOSimulator\build\AOSimulator.exe`）。
> **命令默认给 CMD 和 Git Bash 两套写法，选一套用到底，不要在同一终端里混。**

---

## 1. 前置检查（3 条，全绿才往下走）

### 1.1 VM 在线

**CMD / Git Bash：**

> 注意：Windows 的 `ping.exe` 只认 `-n`，不认 Linux 的 `-c`。Bash 里敲 `ping` 解析到的也是
> `C:\Windows\System32\ping.exe`，所以**两个终端都用 `-n`**（报"选项 -c 需要管理权限"就是踩了这个）。

```bash
ping -n 2 192.168.5.50
```

预期：0% 丢包。不通 → 先启动 VirtualBox 里的 ubuntu2404。

### 1.2 broker 的 1883 端口在监听

**CMD：**

```cmd
powershell -c "(New-Object Net.Sockets.TcpClient('192.168.5.50',1883)).Connected"
```

**Git Bash：**

```bash
timeout 2 bash -c "</dev/tcp/192.168.5.50/1883" && echo BROKER_UP
```

预期：`True` / `BROKER_UP`。

没起来 → 在 VM 里手动启动（guestcontrol 环境下 mosquitto 不会开机自启）：

**Git Bash（宿主机免登录启动 VM 内 broker）：**

```bash
export MSYS_NO_PATHCONV=1
/d/VirtualBox/VBoxManage.exe guestcontrol ubuntu2404 run --exe /bin/bash \
  --username dev --password dev --wait-stdout --wait-stderr -- \
  -c "echo dev | sudo -S -p '' mosquitto -c /etc/mosquitto/mosquitto.conf -d; sleep 1; ss -tln | grep 1883"
```

或者直接在 VM 桌面的终端里跑：

```bash
sudo mosquitto -c /etc/mosquitto/mosquitto.conf -d
```

### 1.3 模拟器 exe 存在

**CMD / Git Bash 相同：**

```bash
ls D:/project/QT/AOSimulator/build/AOSimulator.exe
```

不存在 → `cmake --build build`（在 `D:\project\QT\AOSimulator` 下）。POST_BUILD 会自动 windeployqt，
不需要手动拷 DLL。

---

## 2. 在 VM 里起订阅器（观察端）

> **两个必踩的坑，先读再跑：**
> ① `mosquitto_sub` 输出重定向到文件时是**全缓冲**，进程被杀时缓冲丢失——必须加 `stdbuf -oL` 行缓冲，
> 否则明明收到了消息、日志却是空的；
> ② broker 停机时启动 mosquitto_sub 会直接退出（`Error: Connection refused`），
> 所以**订阅器要在 broker 正常之后启动**。

**在 VM 的终端里执行**（或宿主机用 1.2 的 guestcontrol 写法）：

```bash
rm -f /tmp/sub.log
nohup stdbuf -oL mosquitto_sub -h 127.0.0.1 -t 'ao/#' -v > /tmp/sub.log 2>&1 & disown
sleep 1; kill -0 $! && echo SUBSCRIBER_OK
```

说明：
- `-t 'ao/#'`：订阅全部 ao/ 前缀主题（light 数据 + status 状态）
- `-v`：输出 `topic payload` 两列，方便 grep 统计
- `nohup ... & disown`：驻留后台，终端关了也不退

---

## 3. 启动多设备并发上报（Windows 端）

**CMD：**

```cmd
cd /d D:\project\QT\AOSimulator
build\AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200
```

**Git Bash：**

```bash
cd /d/project/QT/AOSimulator
./build/AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200
```

> CMD 里**不要写 `./`**（`'.' 不是内部或外部命令`）；Git Bash 里必须写 `./`。

启动后预期输出（每 5 秒一条统计）：

```
[farm] 3 devices -> 192.168.5.50:1883 @ 200ms (tick 66ms)
[farm] dev-0 connected 192.168.5.50:1883, will armed
[farm] dev-1 connected 192.168.5.50:1883, will armed
[farm] dev-2 connected 192.168.5.50:1883, will armed
[farm] stats: up 3/3  published 63  cached 0  inflight 0
[farm] stats: up 3/3  published 127  cached 0  inflight 0
```

统计行逐项含义：

| 字段 | 含义 | 并发正常时的值 |
|---|---|---|
| `up n/N` | 在线设备数 | 恒为 `3/3` |
| `published` | 已收到 broker **PUBACK 确认**的数据消息数 | 每 5s 约 +75（3 台 × 每 200ms 一条 = 15 条/s） |
| `cached` | 离线缓存条数 | 恒为 `0`（在线时不进缓存） |
| `inflight` | 在途未确认帧数 | 稳态 `0`，偶发瞬时 >0 属正常 |

---

## 4. 验证（跑满 1 分钟后，另开一个 VM 终端）

### 4.1 总量核对

```bash
wc -l /tmp/sub.log
for i in 0 1 2; do echo dev$i=$(grep -c "aosim-dev-$i/light" /tmp/sub.log); done
```

**判定标准**：

| 检查项 | 预期 |
|---|---|
| 三台设备条数 | **基本相等**（错相轮转，相差 ≤2 属正常） |
| 单台速率 | 约等于运行秒数 × 5（200ms/条） |
| 状态行 | 每个 light 行之间穿插 `status online`（连接时发一次，retain） |

### 4.2 payload 抽查

```bash
grep "aosim-dev-1/light" /tmp/sub.log | tail -2
```

预期（JSON，ao 在 0~4095 之间正弦波动，三台相位不同）：

```
ao/aosim-dev-1/light {"ao":2166,"device":"aosim-dev-1","ts":"2026-12-01T11:12:11.354"}
```

### 4.3 设备独立性抽查（每台一条独立连接的证据）

统计行 `published` 持续增长且三台设备 topic 都在出现、`up 3/3` 从不掉线 →
N 条连接互不干扰，单台断线不影响其余设备（这个行为在场景 2 里会直接演示）。

---

## 5. 收尾

模拟器侧：`Ctrl+C` 退出（或 CMD 里直接关窗）。
订阅器侧（VM）：

```bash
pkill mosquitto_sub
```

---

## 6. 进阶场景（同一条链路，顺手验证）

### 场景 2：遗嘱检测（LWT）

**CMD：**

```cmd
build\AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200 --kill-after 8 --kill-index 1
```

**Git Bash：**

```bash
./build/AOSimulator.exe --mqtt 192.168.5.50:1883 --devices 3 --interval 200 --kill-after 8 --kill-index 1
```

订阅端预期三连：

```
ao/aosim-dev-1/status online      ← 启动上线
ao/aosim-dev-1/status offline     ← 8 秒时崩溃，broker 检测到连接死亡，代发遗嘱
ao/aosim-dev-1/status online      ← 客户端 3 秒自动重连后重新上报
```

同时模拟器输出 `*** dev-1 CRASH ***` 和 `stats: up 2/3`——**其余两台不受影响，继续上报**。

### 场景 3：离线缓存 + QoS 补发

1. 订阅器照常开着；
2. VM 里把 broker 停掉：`sudo pkill -x mosquitto`；
3. 观察模拟器：`up 0/3`，`cached` 每 5s +75（数据进离线缓存，不再盲发）；
   重连错误每 3s 打一次 `Connection refused`（证明重试循环活着）；
4. 重启 broker：`sudo mosquitto -c /etc/mosquitto/mosquitto.conf -d`；
5. 预期：3 秒内 `up 3/3`，`cached` 从 N 直接归 0（整批补发），`published` 一次跳增 N；
   订阅端 `/tmp/sub.log` 行数同步暴涨——**停机期间的数据一条不丢**。

### 场景 4：数据落库（SQLite / MySQL）

> `mosquitto_sub > /tmp/sub.log` 只是把数据存成文本。要真正入库，用
> `tools/mqtt_to_db.py`——订阅 `ao/+/light`，解析 JSON payload，批量写进 `light_log` 表。
> 脚本跑在 **Windows 宿主机**（pip 装依赖方便），通过 TCP 连 VM 的 broker(1883) 和 MySQL(3306)。

#### 4.0 准备（一次性）

**CMD / Git Bash（Windows 侧装依赖）：**

```bash
python -m pip install paho-mqtt pymysql
```

MySQL 侧建库（VM 里，用 1.2 的 guestcontrol 写法，或直接在 VM 终端）：

```bash
sudo mysql -u root -p -e "CREATE DATABASE IF NOT EXISTS ao_iot DEFAULT CHARSET utf8mb4; GRANT ALL ON ao_iot.* TO 'chat'@'%'; FLUSH PRIVILEGES;"
```

#### 4.1 SQLite 后端（零部署，默认）

**CMD：**

```cmd
cd /d D:\project\QT\AOSimulator
python tools\mqtt_to_db.py --broker 192.168.5.50:1883 --backend sqlite --sqlite ao_light.db
```

**Git Bash：**

```bash
cd /d/project/QT/AOSimulator
python tools/mqtt_to_db.py --broker 192.168.5.50:1883 --backend sqlite --sqlite ao_light.db
```

数据库文件默认落在脚本同目录 `mqtt_light.db`（`/tmp` 在 Git Bash 会被转成 Windows Temp，
建议给明确相对文件名）。验证（另开终端）：

```bash
python -c "import sqlite3; c=sqlite3.connect('ao_light.db'); print(c.execute('SELECT COUNT(*) FROM light_log').fetchone()[0], c.execute('SELECT device,COUNT(*) FROM light_log GROUP BY device').fetchall())"
```

#### 4.2 MySQL 后端（写进 VM 的 MySQL）

**CMD：**

```cmd
python tools\mqtt_to_db.py --broker 192.168.5.50:1883 --backend mysql --mysql-host 192.168.5.50 --mysql-user chat --mysql-password chat123456 --mysql-db ao_iot
```

**Git Bash：**

```bash
python tools/mqtt_to_db.py --broker 192.168.5.50:1883 --backend mysql --mysql-host 192.168.5.50 --mysql-user chat --mysql-password chat123456 --mysql-db ao_iot
```

验证（VM 里）：

```bash
mysql -uchat -pchat123456 ao_iot -e "SELECT COUNT(*) total, COUNT(DISTINCT device) devices FROM light_log; SELECT device,COUNT(*) FROM light_log GROUP BY device;"
```

#### 4.3 表结构与行为

| 字段 | 说明 |
|---|---|
| `id` | 自增主键 |
| `ts` | payload 里的设备采集时间（ISO8601，毫秒） |
| `recv_ts` | 落库本机时间（可看出链路延迟） |
| `device` | `aosim-dev-0/1/2`，由 payload 解析 |
| `value` | 光照 AO 值 |

- 订阅 QoS1，`batch 100` + `flush-ms 2000` 批量提交（先到先 flush），降低事务开销；
- 断线自动重连（paho `reconnect_delay_set` 1~10s）；
- `Ctrl+C` 正常退出会 flush 尾批；`kill -9` 最多丢一个批次（≤`batch` 条）；
- 实测：3 设备并发 ~12s 落库约 100 条，三台数量基本相等，`ts` 与 `recv_ts` 相差 <5ms。

#### 数据落点小结（broker 不存数据）

| 落点 | 存什么 | 位置 |
|---|---|---|
| broker 内存 | 普通 light 消息，转发即丢 | 无 |
| `mosquitto.db` | 仅 retain 遗嘱 + 持久会话 + 在途 QoS1/2 | VM `/var/lib/mosquitto/`（实测 429 字节，只有 4 条 status offline） |
| `/tmp/sub.log` | `mosquitto_sub` 重定向的文本 | VM 临时目录 |
| `light_log` 表 | 真正入库的光照数据 | SQLite 文件 / VM MySQL |

> 所以场景 3 的"停机补发一条不丢"靠的是**客户端离线缓存**，不是 broker 帮忙存。

### 常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| `/tmp/sub.log` 行数是 0 但 stats 在涨 | 忘了 `stdbuf -oL`，缓冲丢了 | 加上重来（第 2 步） |
| 订阅器启动即退出 | broker 没起 | 先做 1.2 |
| `Connection refused` 每 3s 一条 | broker 停机中（场景 3 的正常表现） | 不是 bug |
| CMD 里 `./build\...` 报错 | CMD 不认 `./` | 去掉 `./` |
| **broker 停了却仍显示 `up 3/3`，`cached 0`、`inflight` 不断涨** | 旧版 exe 的 `onSocketDisconnected()` 没清 `m_sessionUp`——远端关 TCP 不走 `teardownSocket()`，客户端一直以为在线，帧全塞进在途表 | 重编 `cmake --build build`（已修复，并加了回归用例 `testRemoteCloseMarksOffline`） |
| 重编报 `cannot open output file ... Permission denied` | 模拟器进程还开着，占用 exe | 关掉模拟器窗口再 Build；或 `Stop-Process -Name AOSimulator -Force` |
