#ifndef DEVICEFARM_H
#define DEVICEFARM_H

#include <QObject>
#include <QTimer>
#include <QVector>

class MqttClient;

/*
 * 多设备并发上报模拟器（无界面，纯控制台输出）。
 *
 *   AOSimulator --mqtt 192.168.5.50:1883 --devices 3 [--kill-after 8 --kill-index 1]
 *
 * 每台"虚拟设备"：
 *   - 独立一条 MQTT 连接（独立 clientId，才有独立的遗嘱）
 *   - 遗嘱：connect 断了 → broker 代发 ao/<device>/status = "offline"（retain）
 *   - 上线后主动发 ao/<device>/status = "online"（retain 覆盖遗嘱）
 *   - 每 intervalMs 发布 ao/<device>/light = {"ts":...,"device":...,"ao":NNNN}（QoS1）
 *   - --kill-after 到点后对指定设备 killConnection()：不发 DISCONNECT 直接断 socket，
 *     真实 broker 会立即触发遗嘱 —— 这就是 LWT 的在线演示
 *
 * 每台设备相位错开，波形才看得出是不同传感器。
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

private:
    QString deviceTopic(int i, const char *leaf) const;
    void    printStats();

    Config                m_cfg;
    QVector<MqttClient *> m_devices;
    QTimer                m_pubTimer;      // 全部设备共用一个节拍，逐台错相发布
    QTimer                m_statTimer;
    qint64                m_seq = 0;
};

#endif // DEVICEFARM_H
