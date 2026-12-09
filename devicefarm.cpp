#include "devicefarm.h"
#include "mqttclient.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtMath>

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
    qRegisterMetaType<DeviceFarm::Stats>("DeviceFarm::Stats");
}

DeviceFarm::~DeviceFarm()
{
    stop();
}

QString DeviceFarm::deviceTopic(int i, const char *leaf) const
{
    return QStringLiteral("ao/aosim-dev-%1/%2").arg(i).arg(QLatin1String(leaf));
}

void DeviceFarm::start()
{
    if (m_running)
        stop();

    g_clock.start();
    m_seq = 0;
    m_running = true;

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
            emit log(QStringLiteral("[farm] dev-%1 已连接 %2，遗嘱已布防").arg(idx).arg(peer));
        });
        connect(dev, &MqttClient::disconnected, this, [this, idx]() {
            emit log(QStringLiteral("[farm] dev-%1 断开（离线缓存 %2）")
                         .arg(idx).arg(m_devices[idx]->offlineCount()));
        });
        connect(dev, &MqttClient::published, this, [this, idx](const QString &topic) {
            if (!topic.contains(QStringLiteral("status")))
                ++m_seq;                              // 只统计数据消息
        });
        connect(dev, &MqttClient::errorOccurred, this, [this, idx](const QString &why) {
            emit log(QStringLiteral("[farm] dev-%1 错误：%2").arg(idx).arg(why));
        });

        // 错相启动：设备 0 立即连，后面每台错开 phaseStep，避免同一瞬间建 N 条连接
        QTimer::singleShot(idx * phaseStep, this, [this, dev]() {
            if (m_running && dev)
                dev->connectTo(m_cfg.host, m_cfg.port);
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

    // 统计输出：5s 一次，GUI 显示 / 命令行也能看到
    connect(&m_statTimer, &QTimer::timeout, this, &DeviceFarm::emitStats);
    m_statTimer.start(5000);

    emit log(QStringLiteral("[farm] %1 台设备 → %2:%3，间隔 %4ms（节拍 %5ms）")
                 .arg(m_cfg.devices).arg(m_cfg.host).arg(m_cfg.port)
                 .arg(m_cfg.intervalMs).arg(tick));
    emitStats();

    // 模拟崩溃：到点后对指定设备 killConnection()（不发 DISCONNECT → broker 发遗嘱）
    if (m_cfg.killAfterSec > 0 && m_cfg.killIndex >= 0
        && m_cfg.killIndex < m_cfg.devices) {
        const int idx = m_cfg.killIndex;
        QTimer::singleShot(m_cfg.killAfterSec * 1000, this, [this, idx]() {
            if (!m_running)
                return;
            emit log(QStringLiteral("[farm] *** dev-%1 模拟崩溃（直接断连，等 broker 发遗嘱）***")
                         .arg(idx));
            m_devices[idx]->killConnection();
        });
    }
}

void DeviceFarm::stop()
{
    if (!m_running && m_devices.isEmpty())
        return;
    m_running = false;
    m_pubTimer.stop();
    m_statTimer.stop();

    // 优雅断开：让每台设备发 DISCONNECT，broker 不会误发遗嘱
    for (MqttClient *dev : m_devices) {
        disconnect(dev, nullptr, this, nullptr);
        dev->disconnectFromHost();
        dev->deleteLater();
    }
    m_devices.clear();
    emit log(QStringLiteral("[farm] 已停止，设备全部下线"));
    emitStats();
}

DeviceFarm::Stats DeviceFarm::stats() const
{
    Stats s;
    s.total = m_devices.size();
    for (MqttClient *d : m_devices) {
        if (d->isConnected()) ++s.up;
        s.cached   += d->offlineCount();
        s.inflight += d->inflightCount();
    }
    s.published = m_seq;
    return s;
}

void DeviceFarm::emitStats()
{
    emit statsReady(stats());
}
