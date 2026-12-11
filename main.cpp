#include "mainwindow.h"
#include "devicefarm.h"
#include "modbusslaveserver.h"
#include "udppublisher.h"

#include <QApplication>
#include <QLocale>
#include <QTranslator>
#include <QCommandLineParser>
#include <QTimer>

#include <cstdio>

// --modbus 的端口是「可省」的：`--modbus` 后紧跟的若不是数字（比如 `--mbap`、
// `--slave-id`），QCommandLineParser 会把那个选项当成端口值吞掉，
// 导致后面的 --mbap 失效、从站悄悄退回 RTU + 9502。这里先规范化：
// 没有数字端口时补成 `--modbus=0`，让解析器明确看到「没给端口」。
static QStringList normalizeArgs(const QStringList &in)
{
    QStringList out;
    for (int i = 0; i < in.size(); ++i) {
        const QString &arg = in.at(i);
        if (arg == QLatin1String("--modbus")) {
            bool nextIsPort = false;
            if (i + 1 < in.size()) {
                const QString &next = in.at(i + 1);
                if (!next.startsWith(QLatin1Char('-')) && !next.trimmed().isEmpty()) {
                    bool ok = false;
                    next.toUShort(&ok);
                    nextIsPort = ok;
                }
            }
            out << (nextIsPort ? arg : arg + QLatin1String("=0"));
            continue;
        }
        out << arg;
    }
    return out;
}

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = "AOSimulator_" + QLocale(locale).name();
        if (translator.load(":/i18n/" + baseName)) {
            a.installTranslator(&translator);
            break;
        }
    }

    // 无界面模式：--mqtt host:port --devices N，模拟 N 台设备直连 MQTT broker 并发上报。
    // 走 QCommandLineParser 解析，--kill-after/--kill-index 用于遗嘱（LWT）演示。
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("光照模拟器：图形界面含 TCP 推流(Modbus帧)/MQTT 农场/Modbus RTU/TCP 从站/"
                       "UDP 多通道/UDP 多端口；"
                       "命令行可无界面跑 MQTT 农场、Modbus 从站、UDP 多通道或多端口推流"));
    parser.addHelpOption();
    QCommandLineOption mqttOpt(QStringList() << "mqtt",
        QStringLiteral("MQTT broker 地址 host:port（给此选项即进入无界面设备农场模式）"),
        QStringLiteral("host:port"));
    QCommandLineOption devicesOpt(QStringList() << "devices",
        QStringLiteral("模拟设备数（默认 3）"), QStringLiteral("n"), QStringLiteral("3"));
    QCommandLineOption intervalOpt(QStringList() << "interval",
        QStringLiteral("每台设备上报间隔 ms（默认 200）"), QStringLiteral("ms"), QStringLiteral("200"));
    QCommandLineOption killAfterOpt(QStringList() << "kill-after",
        QStringLiteral("N 秒后对指定设备模拟崩溃（不发 DISCONNECT）"), QStringLiteral("sec"), QStringLiteral("0"));
    QCommandLineOption killIdxOpt(QStringList() << "kill-index",
        QStringLiteral("崩溃的设备序号（默认 0）"), QStringLiteral("i"), QStringLiteral("0"));
    QCommandLineOption modbusOpt(QStringList() << "modbus",
        QStringLiteral("Modbus 从站监听端口（给此选项即进入无界面从站模式；"
                       "缺省端口：RTU over TCP = 9502，加 --mbap = 9503）"),
        QStringLiteral("port"));
    QCommandLineOption slaveIdOpt(QStringList() << "slave-id",
        QStringLiteral("Modbus 从站地址 1~247（默认 1）"), QStringLiteral("id"), QStringLiteral("1"));
    QCommandLineOption mbapOpt(QStringList() << "mbap",
        QStringLiteral("配合 --modbus：走标准 Modbus TCP（7B MBAP 头），默认 RTU over TCP"));
    QCommandLineOption autostartOpt(QStringList() << "autostart",
        QStringLiteral("GUI 启动后按当前模式自动开始（脚本化验证用）"));
    QCommandLineOption modeOpt(QStringList() << "mode",
        QStringLiteral("GUI 启动时选工作模式 1~6（1 TCP推流 2 MQTT农场 3 Modbus RTU从站 "
                       "4 Modbus TCP从站 5 UDP多通道 6 UDP多端口），缺省 1"),
        QStringLiteral("n"), QStringLiteral("1"));
    QCommandLineOption udpOpt(QStringList() << "udp",
        QStringLiteral("UDP 多通道推流目标 host:port（给此选项即进入无界面 UDP 模式）"),
        QStringLiteral("host:port"));
    QCommandLineOption udpChannelsOpt(QStringList() << "udp-channels",
        QStringLiteral("UDP 推流通道数 1~8（默认 8）"), QStringLiteral("n"), QStringLiteral("8"));
    QCommandLineOption udpIntervalOpt(QStringList() << "udp-interval",
        QStringLiteral("UDP 推流间隔 ms（默认 100）"), QStringLiteral("ms"), QStringLiteral("100"));
    QCommandLineOption udpMultiOpt(QStringList() << "udp-multi",
        QStringLiteral("UDP 多端口推流目标 host:起始端口（每端口 1 通道，默认 9001~9010）"),
        QStringLiteral("host:port"));
    QCommandLineOption udpPortCountOpt(QStringList() << "udp-port-count",
        QStringLiteral("配合 --udp-multi：端口个数（默认 10）"), QStringLiteral("n"), QStringLiteral("10"));
    parser.addOptions({mqttOpt, devicesOpt, intervalOpt, killAfterOpt, killIdxOpt,
                       modbusOpt, slaveIdOpt, mbapOpt, autostartOpt, modeOpt,
                       udpOpt, udpChannelsOpt, udpIntervalOpt,
                       udpMultiOpt, udpPortCountOpt});
    parser.process(normalizeArgs(a.arguments()));

    // Modbus RTU over TCP 从站：AOMonitor 主站轮询 → 这里回 03 响应
    if (parser.isSet(modbusOpt)) {
        ModbusSlaveServer::Config cfg;
        const QString mv = parser.value(modbusOpt).trimmed();
        const int colon = mv.lastIndexOf(QLatin1Char(':'));
        const quint16 port = (colon >= 0 ? mv.mid(colon + 1) : mv).toUShort();
        const bool mbap = parser.isSet(mbapOpt);
        // 不给端口时按链路类型取默认：RTU over TCP = 9502，标准 Modbus TCP(MBAP) = 9503。
        // 两条默认错开，方便同时起两个从站/AOMonitor 两条链路互不打架。
        cfg.port = port > 0 ? port : (mbap ? 9503 : 9502);
        cfg.slaveId = static_cast<quint8>(qBound(1, parser.value(slaveIdOpt).toInt(), 247));
        cfg.mbap = mbap;

        ModbusSlaveServer server(cfg);
        QObject::connect(&server, &ModbusSlaveServer::log, &a, [](const QString &line) {
            fprintf(stdout, "%s\n", line.toUtf8().constData());
            fflush(stdout);
        });
        if (!server.listen())
            return 1;
        return QApplication::exec();
    }

    if (parser.isSet(mqttOpt)) {
        DeviceFarm::Config cfg;
        const QString addr = parser.value(mqttOpt);
        const int colon = addr.lastIndexOf(QLatin1Char(':'));
        cfg.host = colon > 0 ? addr.left(colon) : addr;
        cfg.port = colon > 0 ? addr.mid(colon + 1).toUShort() : 1883;
        cfg.devices    = qBound(1, parser.value(devicesOpt).toInt(), 32);
        cfg.intervalMs = qBound(20, parser.value(intervalOpt).toInt(), 60000);
        cfg.killAfterSec = parser.value(killAfterOpt).toInt();
        cfg.killIndex    = parser.value(killIdxOpt).toInt();

        DeviceFarm farm(cfg);
        QObject::connect(&farm, &DeviceFarm::log, &a, [](const QString &line) {
            fprintf(stdout, "%s\n", line.toUtf8().constData());
            fflush(stdout);
        });
        QObject::connect(&farm, &DeviceFarm::statsReady, &a,
                         [](const DeviceFarm::Stats &s) {
            fprintf(stdout, "[farm] stats: up %d/%d  published %lld  cached %d  inflight %d\n",
                    s.up, s.total, s.published, s.cached, s.inflight);
            fflush(stdout);
        });
        farm.start();
        return QApplication::exec();
    }

    // UDP 多通道推流：向 host:port 发 SEQ 二进制帧，配合 AOMonitor 的并发 UDP 采集
    if (parser.isSet(udpOpt)) {
        const QString addr = parser.value(udpOpt).trimmed();
        const int colon = addr.lastIndexOf(QLatin1Char(':'));
        const QString host = colon > 0 ? addr.left(colon) : addr;
        const quint16 port = colon > 0 ? addr.mid(colon + 1).toUShort() : 9001;
        UdpPublisher pub;
        QObject::connect(&pub, &UdpPublisher::log, &a, [](const QString &line) {
            fprintf(stdout, "%s\n", line.toUtf8().constData());
            fflush(stdout);
        });
        pub.setChannels(qBound(1, parser.value(udpChannelsOpt).toInt(), 8));
        pub.setWave(UdpPublisher::Wave::Sine);
        if (!pub.start(host, port > 0 ? port : 9001,
                       qBound(10, parser.value(udpIntervalOpt).toInt(), 5000)))
            return 1;
        return QApplication::exec();
    }

    // UDP 多端口推流：每个端口一条独立数据流（每端口 1 通道，ch 恒 0），
    // 配合 AOMonitor 的「UDP多端口」数据源（该数据源按端口分流、绑 N 个 socket）
    if (parser.isSet(udpMultiOpt)) {
        const QString addr = parser.value(udpMultiOpt).trimmed();
        const int colon = addr.lastIndexOf(QLatin1Char(':'));
        const QString host = colon > 0 ? addr.left(colon) : addr;
        const quint16 base = colon > 0 ? addr.mid(colon + 1).toUShort() : 9001;
        UdpPublisher pub;
        QObject::connect(&pub, &UdpPublisher::log, &a, [](const QString &line) {
            fprintf(stdout, "%s\n", line.toUtf8().constData());
            fflush(stdout);
        });
        pub.setPortCount(qBound(2, parser.value(udpPortCountOpt).toInt(), 32));
        pub.setWave(UdpPublisher::Wave::Sine);
        if (!pub.start(host, base > 0 ? base : 9001,
                       qBound(10, parser.value(udpIntervalOpt).toInt(), 5000)))
            return 1;
        // 周期性打发送计数，便于脚本确认真的在发（UDP 无回执）
        QTimer tick;
        QObject::connect(&tick, &QTimer::timeout, &a, [&pub]() {
            fprintf(stdout, "[udp] 已发数据报 %lld / SEQ 帧 %lld\n",
                    static_cast<long long>(pub.framesSent()),
                    static_cast<long long>(pub.fieldsSent()));
            fflush(stdout);
        });
        tick.start(2000);
        return QApplication::exec();
    }

    MainWindow w;
    if (parser.isSet(modeOpt))
        w.selectMode(parser.value(modeOpt).toInt());
    w.show();
    if (parser.isSet(autostartOpt))
        w.startWithDefaults();
    return QApplication::exec();
}
