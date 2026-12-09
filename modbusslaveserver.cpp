#include "modbusslaveserver.h"

#include <QHostAddress>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QtMath>

ModbusSlaveServer::ModbusSlaveServer(const Config &cfg, QObject *parent)
    : QObject(parent)
    , m_cfg(cfg)
{
    m_regs.insert(m_cfg.aoReg, 1800);      // 初始中点值

    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, &ModbusSlaveServer::onNewConnection);

    // AO 值定时变化：正弦为主 + 少量噪声，曲线看起来像真实光敏读数
    m_timer = new QTimer(this);
    m_timer->setInterval(qBound(20, m_cfg.intervalMs, 5000));
    connect(m_timer, &QTimer::timeout, this, &ModbusSlaveServer::tick);
}

bool ModbusSlaveServer::listen()
{
    if (!m_server->listen(QHostAddress::Any, m_cfg.port)) {
        emit log(QStringLiteral("[modbus] 监听 %1 失败：%2")
                     .arg(m_cfg.port).arg(m_server->errorString()));
        return false;
    }
    m_timer->setInterval(qBound(20, m_cfg.intervalMs, 5000));
    m_timer->start();
    emit log(QStringLiteral("[modbus] 从站已启动 0.0.0.0:%1 · slave=%2 · 寄存器 %3 = AO · %4")
                 .arg(m_server->serverPort()).arg(m_cfg.slaveId).arg(m_cfg.aoReg)
                 .arg(m_cfg.mbap ? QStringLiteral("Modbus TCP(MBAP)") : QStringLiteral("RTU over TCP")));
    return true;
}

void ModbusSlaveServer::stop()
{
    if (m_timer->isActive())
        m_timer->stop();
    if (m_server && m_server->isListening())
        m_server->close();

    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        QTcpSocket *sock = it.key();
        auto *parser = it.value();
        if (parser) parser->deleteLater();
        auto *framer = m_framers.value(sock);
        if (framer) framer->deleteLater();
        sock->disconnectFromHost();
        sock->deleteLater();
    }
    m_clients.clear();
    m_framers.clear();
    m_lastTxId.clear();
    emit log(QStringLiteral("[modbus] 从站已停止"));
}

quint16 ModbusSlaveServer::port() const
{
    return m_server && m_server->isListening() ? m_server->serverPort() : 0;
}

void ModbusSlaveServer::onNewConnection()
{
    while (QTcpSocket *sock = m_server->nextPendingConnection()) {
        auto *parser = new ModbusRtuParser(this);
        parser->setRole(ModbusRtuParser::Role::Slave);
        parser->setBaudRate(0);                       // TCP：固定 10ms 静默窗口
        m_clients.insert(sock, parser);

        // MBAP 模式：请求先经分帧器剥 7B 头、记下事务 ID，再转成 RTU 喂解析器
        if (m_cfg.mbap) {
            auto *framer = new ModbusTcpFramer(this);
            m_framers.insert(sock, framer);
            connect(framer, &ModbusTcpFramer::aduReady, this,
                    [this, sock](const QByteArray &adu, quint16 txId, quint8) {
                        m_lastTxId.insert(sock, txId);
                        const QByteArray rtu = ModbusTcpFramer::mbapToRtu(adu);
                        if (!rtu.isEmpty())
                            m_clients.value(sock)->feed(rtu);
                    });
            connect(framer, &ModbusTcpFramer::badAdu, this,
                    [this](const QByteArray &, const QString &why) {
                        emit log(QStringLiteral("[modbus] 坏 MBAP ADU：%1").arg(why));
                    });
        }

        connect(sock, &QTcpSocket::readyRead, this, [this, sock]() { onReadyRead(sock); });
        connect(sock, &QTcpSocket::disconnected, this, [this, sock]() { onDisconnected(sock); });
        connect(parser, &ModbusRtuParser::frameDecoded, this,
                [this, sock](const ModbusFrame &f) { handleFrame(sock, f); });
        connect(parser, &ModbusRtuParser::badFrame, this,
                [this](const QByteArray &raw, const QString &why) {
                    emit log(QStringLiteral("[modbus] 坏帧 %1：%2")
                                 .arg(QString::fromLatin1(raw.toHex(' ')), why));
                });

        emit log(QStringLiteral("[modbus] 客户端 %1:%2 已连接（当前 %3 个）")
                     .arg(sock->peerAddress().toString()).arg(sock->peerPort())
                     .arg(m_clients.size()));
    }
}

void ModbusSlaveServer::onReadyRead(QTcpSocket *sock)
{
    const QByteArray bytes = sock->readAll();
    if (bytes.isEmpty())
        return;
    if (m_cfg.mbap) {
        auto *framer = m_framers.value(sock);
        if (framer)
            framer->feed(bytes);
    } else {
        auto *parser = m_clients.value(sock);
        if (parser)
            parser->feed(bytes);
    }
}

void ModbusSlaveServer::onDisconnected(QTcpSocket *sock)
{
    auto *parser = m_clients.take(sock);
    if (parser)
        parser->deleteLater();
    auto *framer = m_framers.take(sock);
    if (framer)
        framer->deleteLater();
    m_lastTxId.remove(sock);
    emit log(QStringLiteral("[modbus] 客户端断开（剩余 %1 个）").arg(m_clients.size()));
    sock->deleteLater();
}

// 统一出口：RTU 直接写；MBAP 则把 RTU 响应转成带同一事务 ID 的 ADU。
void ModbusSlaveServer::reply(QTcpSocket *sock, const QByteArray &rtuFrame)
{
    if (!sock || rtuFrame.isEmpty())
        return;
    if (m_cfg.mbap) {
        sock->write(ModbusTcpFramer::rtuToMbap(rtuFrame, m_lastTxId.value(sock, 0)));
    } else {
        sock->write(rtuFrame);
    }
}

void ModbusSlaveServer::handleFrame(QTcpSocket *sock, const ModbusFrame &frame)
{
    if (frame.addr != m_cfg.slaveId) {                // 地址不匹配：按规范不响应
        emit log(QStringLiteral("[modbus] 忽略 从站地址 %1（本机 %2）")
                     .arg(frame.addr).arg(m_cfg.slaveId));
        return;
    }

    const QByteArray &d = frame.data;

    // 03 / 04 读寄存器：start(2) + count(2)
    if (frame.func == 0x03 || frame.func == 0x04) {
        if (d.size() < 4) {
            reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x03));
            return;
        }
        const quint16 start = static_cast<quint16>(
            (static_cast<quint8>(d[0]) << 8) | static_cast<quint8>(d[1]));
        const quint16 count = static_cast<quint16>(
            (static_cast<quint8>(d[2]) << 8) | static_cast<quint8>(d[3]));
        if (count == 0 || count > 125) {              // 非法数量
            reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x03));
            return;
        }

        QList<quint16> values;
        values.reserve(count);
        for (quint16 i = 0; i < count; ++i)
            values.append(m_regs.value(static_cast<quint16>(start + i), 0));

        reply(sock, ModbusRtuParser::buildReadResponse(frame.addr, frame.func, values));
        emit log(QStringLiteral("[modbus] %1 读 reg=%2 cnt=%3 → %4")
                     .arg(frame.func == 0x03 ? QStringLiteral("03") : QStringLiteral("04"))
                     .arg(start).arg(count).arg(values.value(0)));
        return;
    }

    // 06 写单寄存器：reg(2) + value(2)，响应回显原帧
    if (frame.func == 0x06) {
        if (d.size() < 4) {
            reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x03));
            return;
        }
        const quint16 reg = static_cast<quint16>(
            (static_cast<quint8>(d[0]) << 8) | static_cast<quint8>(d[1]));
        const quint16 val = static_cast<quint16>(
            (static_cast<quint8>(d[2]) << 8) | static_cast<quint8>(d[3]));
        m_regs.insert(reg, val);
        reply(sock, frame.raw);                       // 06 响应与请求同构
        emit log(QStringLiteral("[modbus] 06 写 reg=%1 = %2").arg(reg).arg(val));
        return;
    }

    // 10 写多寄存器：start(2) count(2) byteCount(1) data...
    if (frame.func == 0x10) {
        if (d.size() < 5) {
            reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x03));
            return;
        }
        const quint16 start = static_cast<quint16>(
            (static_cast<quint8>(d[0]) << 8) | static_cast<quint8>(d[1]));
        const quint16 count = static_cast<quint16>(
            (static_cast<quint8>(d[2]) << 8) | static_cast<quint8>(d[3]));
        const quint8 byteCount = static_cast<quint8>(d[4]);
        if (byteCount != count * 2 || d.size() < 5 + byteCount) {
            reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x03));
            return;
        }
        for (quint16 i = 0; i < count; ++i) {
            const int off = 5 + i * 2;
            const quint16 v = static_cast<quint16>(
                (static_cast<quint8>(d[off]) << 8) | static_cast<quint8>(d[off + 1]));
            m_regs.insert(static_cast<quint16>(start + i), v);
        }
        // 10 响应：addr func start(2) count(2) + CRC
        QByteArray resp;
        resp.append(static_cast<char>(frame.addr));
        resp.append(static_cast<char>(0x10));
        resp.append(static_cast<char>((start >> 8) & 0xFF));
        resp.append(static_cast<char>(start & 0xFF));
        resp.append(static_cast<char>((count >> 8) & 0xFF));
        resp.append(static_cast<char>(count & 0xFF));
        reply(sock, ModbusRtuParser::appendCrc(resp));
        emit log(QStringLiteral("[modbus] 10 写 reg=%1 cnt=%2").arg(start).arg(count));
        return;
    }

    // 其他功能码：异常 01（非法功能）
    reply(sock, ModbusRtuParser::buildException(frame.addr, frame.func, 0x01));
    emit log(QStringLiteral("[modbus] 不支持的功能码 0x%1，回异常 01")
                 .arg(frame.func, 2, 16, QLatin1Char('0')));
}

void ModbusSlaveServer::tick()
{
    quint16 v;
    if (m_aoOverride) {
        v = m_aoOverride();                        // GUI 波形源（恒值/正弦/阶跃/噪声）
    } else {
        m_phase += 0.15;
        const double base = 1800.0 + 1500.0 * qSin(m_phase);
        const int noise = QRandomGenerator::global()->bounded(-80, 81);
        v = static_cast<quint16>(qBound(0, static_cast<int>(base) + noise, 4095));
    }
    m_regs.insert(m_cfg.aoReg, v);
}
