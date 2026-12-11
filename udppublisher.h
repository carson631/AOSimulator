#ifndef UDPPUBLISHER_H
#define UDPPUBLISHER_H

#include <QObject>
#include <QElapsedTimer>
#include <QVector>

#include "seqproto.h"

class QUdpSocket;
class QTimer;

// UDP 光敏推流器（SEQ 二进制帧），两种拓扑：
//
// ① 单端口多通道（portCount == 1，原来的行为）
//    每拍把 N 通道打包进一个数据报：每通道一个 23 字节定长帧，共享同一 ts。
//    seq 全局单调增，一拍占 seqBase..seqBase+N-1；ts 统一时标用于收端时基对齐。
//
// ② 多端口单通道（portCount > 1，配合 AOMonitor 的「UDP多端口」数据源）
//    同时向 basePort .. basePort+N-1 各发一路，每个端口只承载 1 个通道（ch 恒 0，
//    端口号才是通道身份）。这里刻意让**每个端口各自一条 seq 序列**：
//    端口之间是相互独立的数据流，收端也是每端口一个序号校验器；若共用一个全局
//    计数器，每端口看到的序号会以 N 为步长跳变，会被误判成"一直丢包"。
//    ts 仍然取自同一个毫秒时钟 —— 多路共享时基，收端才能按时间并排画。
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

    void setChannels(int n);             // 1~8，默认 8（仅单端口模式用）
    void setPortCount(int n);            // 1=单端口；>1=从 base 起连续 n 个端口，每端口 1 通道
    int  portCount() const { return m_portCount; }
    void setWave(Wave w);
    void setSlaveId(int id);             // 仅作日志标识，报文不含从站号
    void setBundle(bool bundle);         // true=一包多通道，false=每通道一包

    qint64 framesSent() const { return m_frames; }   // 数据报数
    qint64 fieldsSent() const { return m_fields; }   // SEQ 帧数

    // 供单测：生成一拍的二进制帧流（不发送），确定性可控。
    // seqBase 指定本拍起始序号；ts 显式传入便于测试。
    QByteArray makeBatch(qint64 tick, quint64 seqBase, quint64 ts);

    // 供单测：多端口模式下"第 index 个端口这一拍"的帧（ch=0，序号取该端口自己的序列）
    QByteArray makePortFrame(int index, qint64 tick, quint64 seq, quint64 ts);

signals:
    void log(const QString &line);

private slots:
    void onTick();

private:
    qint64 valueAt(int ch, qint64 tick) const;

    QUdpSocket *m_socket = nullptr;              // 单端口模式（也是多端口模式的"第 0 个"之外的模板）
    QVector<QUdpSocket *> m_portSocks;           // 多端口模式：每端口一个 socket
    QTimer      *m_timer = nullptr;
    QElapsedTimer m_clock;               // 统一时标源（毫秒）
    QString  m_host;
    quint16  m_port = 0;
    int      m_channels = 8;
    int      m_portCount = 1;
    int      m_slaveId = 1;
    Wave     m_wave = Wave::Constant;
    bool     m_bundle = true;
    qint64   m_tick = 0;
    quint64  m_seq  = 0;                 // 单端口模式：全局序号（每发一帧 +1）
    QVector<quint64> m_seqPerPort;       // 多端口模式：每端口自己的序号
    qint64   m_frames = 0;
    qint64   m_fields = 0;
};

#endif // UDPPUBLISHER_H
