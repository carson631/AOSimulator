#include "mainwindow.h"
#include "devicefarm.h"

#include <QApplication>
#include <QLocale>
#include <QTranslator>
#include <QCommandLineParser>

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
        QStringLiteral("光照模拟器：TCP 模式（默认窗口）或 MQTT 设备农场模式"));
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
    parser.addOptions({mqttOpt, devicesOpt, intervalOpt, killAfterOpt, killIdxOpt});
    parser.process(a);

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
        farm.start();
        return QApplication::exec();
    }

    MainWindow w;
    w.show();
    if (a.arguments().contains(QStringLiteral("--autostart")))
        w.startWithDefaults();
    return QApplication::exec();
}
