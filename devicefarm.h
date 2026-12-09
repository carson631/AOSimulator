#ifndef DEVICEFARM_H
#define DEVICEFARM_H

#include <QObject>
#include <QTimer>
#include <QVector>

class MqttClient;

/*
 * 多设备并发上报模拟器（可无界面跑，也可挂到 GUI 日志上）。
 *
 *   命令行：AOSimulator --mqtt 192.168.5.50:1883 --devices 3 [--kill-after 8 --kill-index 1]
 *   GUI：模式选「MQTT 设备农场」，参数填 broker/设备数/间隔
 *
 * 每台"虚拟设备"：
 *   - 独立一条 MQTT 连接（独立 clientId，才有独立的遗嘱）
 *   - 遗嘱：connect 断了 → broker 代发 ao/<device>/status = "offline"（retain）
 *   - 上线后主动发 ao/<device>/status = "online"（retain 覆盖遗嘱）
 *   - 每 intervalMs 发布 ao/<device>/light = {"ts":...,"device":...,"ao":NNNN}（QoS1）
 *   - killAfterSec 到点后对指定设备 killConnection()：不发 DISCONNECT 直接断 socket，
 *     真实 broker 会立即触发遗嘱 —— 这就是 LWT 的在线演示
 *
 * 生命周期：start() → stop()。GUI 切换模式时调 stop() 干净收摊，
 * 所有日志走 log() 信号（命令行 main 把它转到 stdout，GUI 转到列表框）。
 */
class DeviceFarm : public QObject
{
    Q_OBJECT
public:
    struct Config
    {
        QString host;
        quint16 port       = 1883;
        int     devices    = 3;
        int     intervalMs = 200;
        int     killAfterSec = 0;    // 0 = 不模拟崩溃
        int     killIndex    = -1;   // 崩溃的设备序号（0 起）
    };

    explicit DeviceFarm(const Config &cfg, QObject *parent = nullptr);
    ~DeviceFarm() override;

    void start();
    void stop();                      // 停定时器 + 优雅断所有设备；可重复调用
    bool isRunning() const { return m_running; }
    int  deviceCount() const { return m_devices.size(); }

    // 汇总：在线数 / 已发布数据消息 / 离线缓存 / 在途
    struct Stats { int up = 0; int total = 0; qint64 published = 0; int cached = 0; int inflight = 0; };
    Stats stats() const;

signals:
    void log(const QString &line);
    void statsReady(const Stats &s);

private:
    QString deviceTopic(int i, const char *leaf) const;
    void    emitStats();

    Config                m_cfg;
    QVector<MqttClient *> m_devices;
    QTimer                m_pubTimer;      // 全部设备共用一个节拍，逐台错相发布
    QTimer                m_statTimer;
    qint64                m_seq = 0;
    bool                  m_running = false;
};

Q_DECLARE_METATYPE(DeviceFarm::Stats)

#endif // DEVICEFARM_H
