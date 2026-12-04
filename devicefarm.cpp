#include "devicefarm.h"
#include "mqttclient.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtMath>
#include <cstdio>

namespace {
QElapsedTimer g_clock;      // 波形时间基准，进程内全局即可

QByteArray makePayload(const QString &device, qint64 ao)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("ts"),
               QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    obj.insert(QStringLiteral("device"), device);
    obj.insert(QStringLiteral("ao"), double(ao));
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}
} // namespace

DeviceFarm::DeviceFarm(const Config &cfg, QObject *parent)
    : QObject(parent), m_cfg(cfg)
{
    g_clock.start();
}

DeviceFarm::~DeviceFarm() = default;

QString DeviceFarm::deviceTopic(int i, const char *leaf) const
{
    return QStringLiteral("ao/aosim-dev-%1/%2").arg(i).arg(QLatin1String(leaf));
}

void DeviceFarm::start()
{
    const int phaseStep = qMax(100, m_cfg.intervalMs / qMax(1, m_cfg.devices));

    for (int i = 0; i < m_cfg.devices; ++i) {
        auto *dev = new MqttClient(this);
        dev->setClientId(QStringLiteral("aosim-dev-%1").arg(i));
        dev->setKeepAlive(10);

        // 遗嘱：设备非正常死亡时由 broker 代发 offline（retain 让后来者也能看到）
        MqttWill will;
        will.topic   = deviceTopic(i, "status");
        will.payload = QByteArrayLiteral("offline");
        will.qos     = 1;
        will.retain  = true;
        dev->setWill(will);

        const int idx = i;
        connect(dev, &MqttClient::connected, this, [this, idx](const QString &peer) {
            m_devices[idx]->publish(deviceTopic(idx, "status"),
                                    QByteArrayLiteral("online"), 1, true);
            fprintf(stderr, "[farm] dev-%d connected %s, will armed\n",
                    idx, peer.toUtf8().constData());
            fflush(stderr);
        });
        connect(dev, &MqttClient::disconnected, this, [this, idx]() {
            fprintf(stderr, "[farm] dev-%d disconnected (offline cache=%d)\n",
                    idx, m_devices[idx]->offlineCount());
            fflush(stderr);
        });
        connect(dev, &MqttClient::published, this, [this, idx](const QString &topic) {
            if (!topic.contains(QStringLiteral("status")))
                ++m_seq;                              // 只统计数据消息
        });
        connect(dev, &MqttClient::errorOccurred, this, [idx](const QString &why) {
            fprintf(stderr, "[farm] dev-%d error: %s\n", idx, why.toUtf8().constData());
            fflush(stderr);
        });

        // 错相启动：设备 0 立即连，后面每台错开 phaseStep，避免同一瞬间建 N 条连接
        QTimer::singleShot(idx * phaseStep, this, [dev, &cfg = m_cfg]() {
            dev->connectTo(cfg.host, cfg.port);
        });
        m_devices.append(dev);
    }

    // 发布节拍：按设备序号轮转，每拍只发一台，整轮 = devices * phaseStep
    const int tick = qMax(20, m_cfg.intervalMs / qMax(1, m_cfg.devices));
    connect(&m_pubTimer, &QTimer::timeout, this, [this, tick]() {
        const int n = m_devices.size();
        if (n == 0) return;
        static int cursor = 0;
        const int i = cursor % n;
        ++cursor;

        const double t = double(g_clock.elapsed()) / 1000.0;
        const qint64 ao = qBound(qint64(0),
            qint64(2048.0 + 1500.0 * qSin(t * 0.628 + double(i) * 1.3)
                    + 120.0 * qSin(t * 4.4 + double(i))),
            qint64(4095));
        m_devices[i]->publish(deviceTopic(i, "light"), makePayload(
            QStringLiteral("aosim-dev-%1").arg(i), ao), 1);
    });
    m_pubTimer.start(tick);

    // 统计输出：5s 一行，联调时肉眼确认各设备水位
    connect(&m_statTimer, &QTimer::timeout, this, &DeviceFarm::printStats);
    m_statTimer.start(5000);

    fprintf(stderr, "[farm] %d devices -> %s:%u @ %dms (tick %dms)\n",
            m_cfg.devices, m_cfg.host.toUtf8().constData(), m_cfg.port,
            m_cfg.intervalMs, tick);
    fflush(stderr);

    // 模拟崩溃：到点后对指定设备 killConnection()（不发 DISCONNECT → broker 发遗嘱）
    if (m_cfg.killAfterSec > 0 && m_cfg.killIndex >= 0
        && m_cfg.killIndex < m_cfg.devices) {
        const int idx = m_cfg.killIndex;
        QTimer::singleShot(m_cfg.killAfterSec * 1000, this, [this, idx]() {
            fprintf(stderr, "[farm] *** dev-%d CRASH (abrupt kill, expect broker LWT on %s) ***\n",
                    idx, deviceTopic(idx, "status").toUtf8().constData());
            fflush(stderr);
            m_devices[idx]->killConnection();
        });
    }
}

void DeviceFarm::printStats()
{
    int up = 0, queued = 0, inflight = 0;
    for (MqttClient *d : m_devices) {
        if (d->isConnected()) ++up;
        queued   += d->offlineCount();
        inflight += d->inflightCount();
    }
    fprintf(stderr, "[farm] stats: up %d/%d  published %lld  cached %d  inflight %d\n",
            up, m_devices.size(), m_seq, queued, inflight);
    fflush(stderr);
}
