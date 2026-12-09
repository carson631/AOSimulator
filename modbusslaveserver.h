#ifndef MODBUSSLAVESERVER_H
#define MODBUSSLAVESERVER_H

#include <QHash>
#include <QObject>
#include <QTcpServer>
#include <functional>

#include "modbusrtu.h"

class QTcpSocket;
class QTimer;

// Modbus RTU over TCP 从站 —— 给 AOMonitor 主站轮询用。
//
// 为什么是 "RTU over TCP"：RTU 帧本身不带 TCP 头，直接塞进 TCP 流即可，
// 这也是串口服务器/工业网关最常见的做法（Modbus TCP 则另有 MBAP 头，不在这里实现）。
//
// 寄存器表：
//   0  → AO 光照值（定时变化，模拟传感器读数）
//   1+ → 固定 0，留给扩展
//
// 支持功能码：03/04 读、06 写单寄存器、10 写多寄存器；其余回异常 01（非法功能）。
// 从站地址不匹配时按规范静默（不响应）。
class ModbusSlaveServer : public QObject
{
    Q_OBJECT

public:
    struct Config {
        quint16 port = 9502;
        quint8  slaveId = 1;
        quint16 aoReg = 0;
        int intervalMs = 200;      // AO 值刷新周期
        bool mbap = false;         // true = Modbus TCP（7B MBAP 头）；false = RTU over TCP
    };

    explicit ModbusSlaveServer(const Config &cfg, QObject *parent = nullptr);

    bool listen();
    void stop();                       // 关监听 + 断所有客户端；可重复调用
    bool isRunning() const { return m_server && m_server->isListening(); }
    quint16 port() const;
    int clientCount() const { return m_clients.size(); }
    void setSlaveId(quint8 id) { m_cfg.slaveId = id; }
    void setMbap(bool mbap) { m_cfg.mbap = mbap; }
    void setIntervalMs(int ms) { m_cfg.intervalMs = ms; }
    // 外部 AO 数值源：设了就用它（GUI 波形模式），否则内部正弦
    void setAoOverride(const std::function<quint16()> &fn) { m_aoOverride = fn; }

signals:
    void log(const QString &line);

private:
    void onNewConnection();
    void onReadyRead(QTcpSocket *sock);
    void onDisconnected(QTcpSocket *sock);
    void handleFrame(QTcpSocket *sock, const ModbusFrame &frame);
    void reply(QTcpSocket *sock, const QByteArray &rtuFrame);   // 按链路写响应（RTU / MBAP）
    void tick();

    Config m_cfg;
    QTcpServer *m_server = nullptr;
    QTimer *m_timer = nullptr;
    QHash<QTcpSocket *, ModbusRtuParser *> m_clients;
    QHash<QTcpSocket *, ModbusTcpFramer *> m_framers;    // MBAP 模式：每客户端一个分帧器
    QHash<QTcpSocket *, quint16> m_lastTxId;             // 最近请求的事务 ID，响应原样带回
    QHash<quint16, quint16> m_regs;   // 寄存器表
    double m_phase = 0.0;
    std::function<quint16()> m_aoOverride;  // GUI 波形源；为空则用内部正弦
};

#endif // MODBUSSLAVESERVER_H
