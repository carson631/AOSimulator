#include "mainwindow.h"
#include "devicefarm.h"
#include "modbusslaveserver.h"

#include <QApplication>
#include <QLocale>
#include <QTranslator>
#include <QCommandLineParser>

#include <cstdio>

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
        QStringLiteral("光照模拟器：图形界面含 TCP 推流(Modbus帧)/MQTT 农场/Modbus RTU/TCP 从站；"
                       "命令行可无界面跑 MQTT 农场或 Modbus 从站"));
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
        QStringLiteral("Modbus RTU 从站监听端口（给此选项即进入无界面从站模式，默认 9502）"),
        QStringLiteral("port"));
    QCommandLineOption slaveIdOpt(QStringList() << "slave-id",
        QStringLiteral("Modbus 从站地址 1~247（默认 1）"), QStringLiteral("id"), QStringLiteral("1"));
    QCommandLineOption mbapOpt(QStringList() << "mbap",
        QStringLiteral("配合 --modbus：走标准 Modbus TCP（7B MBAP 头），默认 RTU over TCP"));
    QCommandLineOption autostartOpt(QStringList() << "autostart",
        QStringLiteral("GUI 启动后按当前模式自动开始（脚本化验证用）"));
    parser.addOptions({mqttOpt, devicesOpt, intervalOpt, killAfterOpt, killIdxOpt,
                       modbusOpt, slaveIdOpt, mbapOpt, autostartOpt});
    parser.process(a);

    // Modbus RTU over TCP 从站：AOMonitor 主站轮询 → 这里回 03 响应
    if (parser.isSet(modbusOpt)) {
        ModbusSlaveServer::Config cfg;
        const QString mv = parser.value(modbusOpt).trimmed();
        const int colon = mv.lastIndexOf(QLatin1Char(':'));
        const quint16 port = (colon >= 0 ? mv.mid(colon + 1) : mv).toUShort();
        cfg.port = port > 0 ? port : 9502;
        cfg.slaveId = static_cast<quint8>(qBound(1, parser.value(slaveIdOpt).toInt(), 247));
        cfg.mbap = parser.isSet(mbapOpt);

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

    MainWindow w;
    w.show();
    if (parser.isSet(autostartOpt))
        w.startWithDefaults();
    return QApplication::exec();
}
