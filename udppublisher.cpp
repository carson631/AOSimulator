#include "udppublisher.h"

#include <QUdpSocket>
#include <QHostAddress>
#include <QTimer>
#include <QtMath>
#include <QRandomGenerator>

UdpPublisher::UdpPublisher(QObject *parent)
    : QObject(parent)
    , m_socket(new QUdpSocket(this))
    , m_timer(new QTimer(this))
{
    connect(m_timer, &QTimer::timeout, this, &UdpPublisher::onTick);
}

UdpPublisher::~UdpPublisher()
{
    stop();
}

void UdpPublisher::setChannels(int n) { m_channels = qBound(1, n, 8); }
void UdpPublisher::setPortCount(int n) { m_portCount = qBound(1, n, 32); }
void UdpPublisher::setWave(Wave w)    { m_wave = w; }
void UdpPublisher::setSlaveId(int id) { m_slaveId = id; }
void UdpPublisher::setBundle(bool b)  { m_bundle = b; }

bool UdpPublisher::start(const QString &host, quint16 port, int intervalMs)
{
    stop();
    QHostAddress addr(host);
    if (addr.isNull() && host != QStringLiteral("localhost")) {
        emit log(QStringLiteral("[udp] 目标地址非法：%1").arg(host));
        return false;
    }
    m_host = (host == QStringLiteral("localhost")) ? QStringLiteral("127.0.0.1") : host;
    m_port = port;
    m_tick = 0;
    m_seq  = 0;
    m_frames = 0;
    m_fields = 0;
    m_seqPerPort.fill(0, m_portCount);
    m_clock.start();

    if (m_portCount > 1) {
        // 每端口一个 socket：源端口互不相同，收端才能当作 N 条独立数据流分别绑定。
        // 只建一次，重启用沿用（stop 只停定时器，不销毁 socket）。
        while (m_portSocks.size() < m_portCount)
            m_portSocks.append(new QUdpSocket(this));
        m_timer->setInterval(qMax(10, intervalMs));
        m_timer->start();
        emit log(QStringLiteral("[udp] 多端口推流已启动 → %1:%2~%3 · %4 端口 · 每端口 1 通道 · %5ms · SEQ二进制")
                 .arg(m_host).arg(m_port).arg(quint32(m_port) + quint32(m_portCount) - 1u)
                 .arg(m_portCount).arg(m_timer->interval()));
        onTick();
        return true;
    }

    m_timer->setInterval(qMax(10, intervalMs));
    m_timer->start();
    emit log(QStringLiteral("[udp] 推流已启动 → %1:%2 · %3 通道 · %4ms · SEQ二进制 · %5")
             .arg(m_host).arg(port).arg(m_channels).arg(m_timer->interval())
             .arg(m_bundle ? QStringLiteral("合并包") : QStringLiteral("独立包")));
    onTick();                            // 立即发一拍，不等第一个 interval
    return true;
}

void UdpPublisher::stop()
{
    if (m_timer->isActive())
        m_timer->stop();
}

bool UdpPublisher::isRunning() const
{
    return m_timer->isActive();
}

qint64 UdpPublisher::valueAt(int ch, qint64 tick) const
{
    const double phase = double(tick) * 0.10 + double(ch) * 0.80;  // 通道间错相
    qint64 v = 2048;
    switch (m_wave) {
    case Wave::Constant: v = 2048 + ch * 10; break;
    case Wave::Sine:     v = qint64(1800 + 1500 * qSin(phase)); break;
    case Wave::Step:     v = (qSin(phase) >= 0) ? 3200 : 900; break;
    case Wave::Noise:    v = 2048 + QRandomGenerator::global()->bounded(-120, 121); break;
    }
    return qBound<qint64>(qint64(0), v, qint64(4095));
}

QByteArray UdpPublisher::makeBatch(qint64 tick, quint64 seqBase, quint64 ts)
{
    QByteArray out;
    out.reserve(m_channels * SeqProto::kFrameSize);
    for (int ch = 0; ch < m_channels; ++ch) {
        SeqPacket pkt;
        pkt.seq = seqBase + quint64(ch);
        pkt.ts  = ts;                       // 同一拍所有通道共享统一时标
        pkt.ch  = ch;
        pkt.val = valueAt(ch, tick);
        out += SeqProto::encode(pkt);
    }
    return out;
}

QByteArray UdpPublisher::makePortFrame(int index, qint64 tick, quint64 seq, quint64 ts)
{
    SeqPacket pkt;
    pkt.seq = seq;
    pkt.ts  = ts;                        // 所有端口共享同一毫秒时标 → 收端可按 ts 并排画
    pkt.ch  = 0;                         // 每端口只有一路，通道身份由端口号承载
    pkt.val = valueAt(index, tick);
    return SeqProto::encode(pkt);
}

void UdpPublisher::onTick()
{
    const quint64 ts = quint64(m_clock.elapsed());

    // ---- 多端口单通道：一拍往 N 个端口各发一帧 ----
    if (m_portCount > 1) {
        const QHostAddress addr(m_host);
        for (int i = 0; i < m_portCount && i < m_portSocks.size(); ++i) {
            const QByteArray one = makePortFrame(i, m_tick, m_seqPerPort[i], ts);
            ++m_seqPerPort[i];           // 每端口独立递增
            m_portSocks[i]->writeDatagram(one, addr,
                                          quint16(m_port + quint32(i)));
            ++m_frames;
            ++m_fields;
        }
        ++m_tick;
        return;
    }

    const quint64 seqBase = m_seq;
    const QByteArray batch = makeBatch(m_tick, seqBase, ts);
    if (batch.isEmpty()) return;
    m_seq  += quint64(m_channels);
    ++m_tick;

    if (m_bundle) {
        m_socket->writeDatagram(batch, QHostAddress(m_host), m_port);
        ++m_frames;
        m_fields += m_channels;
    } else {
        // 每通道一个独立包
        for (int ch = 0; ch < m_channels; ++ch) {
            const QByteArray one = batch.mid(ch * SeqProto::kFrameSize, SeqProto::kFrameSize);
            m_socket->writeDatagram(one, QHostAddress(m_host), m_port);
            ++m_frames;
            ++m_fields;
        }
    }
}
