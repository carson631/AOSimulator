#ifndef UDPPUBLISHER_H
#define UDPPUBLISHER_H

#include <QObject>
#include <QElapsedTimer>

#include "seqproto.h"

class QUdpSocket;
class QTimer;

// UDP 多通道光敏推流器（SEQ 二进制帧）。
// 每拍把 N 通道打包进一个数据报：每通道一个 23 字节定长帧，共享同一 ts。
// seq 全局单调增，一拍占 seqBase..seqBase+N-1；ts 统一时标用于收端时基对齐。
class UdpPublisher : public QObject
{
    Q_OBJECT

public:
    enum class Wave { Constant, Sine, Step, Noise };

    explicit UdpPublisher(QObject *parent = nullptr);
    ~UdpPublisher() override;

    // 目标地址与端口。返回是否成功（UDP 无连接，只要目标合法即 true）
    bool start(const QString &host, quint16 port, int intervalMs = 100);
    void stop();
    bool isRunning() const;

    void setChannels(int n);             // 1~8，默认 8
    void setWave(Wave w);
    void setSlaveId(int id);             // 仅作日志标识，报文不含从站号
    void setBundle(bool bundle);         // true=一包多通道，false=每通道一包

    qint64 framesSent() const { return m_frames; }   // 数据报数
    qint64 fieldsSent() const { return m_fields; }   // SEQ 帧数

    // 供单测：生成一拍的二进制帧流（不发送），确定性可控。
    // seqBase 指定本拍起始序号；ts 显式传入便于测试。
    QByteArray makeBatch(qint64 tick, quint64 seqBase, quint64 ts);

signals:
    void log(const QString &line);

private slots:
    void onTick();

private:
    qint64 valueAt(int ch, qint64 tick) const;

    QUdpSocket *m_socket = nullptr;
    QTimer      *m_timer = nullptr;
    QElapsedTimer m_clock;               // 统一时标源（毫秒）
    QString  m_host;
    quint16  m_port = 0;
    int      m_channels = 8;
    int      m_slaveId = 1;
    Wave     m_wave = Wave::Constant;
    bool     m_bundle = true;
    qint64   m_tick = 0;
    quint64  m_seq  = 0;                 // 全局序号（每发一帧 +1）
    qint64   m_frames = 0;
    qint64   m_fields = 0;
};

#endif // UDPPUBLISHER_H
