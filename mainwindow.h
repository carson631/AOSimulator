#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include "simulator.h"
#include "devicefarm.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

class QSpinBox;
class QComboBox;
class QPushButton;
class QLabel;
class QListWidget;
class QLineEdit;
class QWidget;
class QCheckBox;
class ModbusSlaveServer;
class UdpPublisher;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // 供单元测试访问核心与控件（objectName 见构造函数）
    SimulatorCore *core() const { return m_core; }

    // 用界面当前参数直接启动监听（--autostart 走这里，便于脚本化验证）
    void startWithDefaults() { onStart(); }

    // 按工作模式编号（1~5，即「工作模式」下拉的序号）切换面板，供 --mode 与单测使用
    void selectMode(int mode);

private slots:
    void onStart();
    void onStop();
    void onModeChanged(int idx);
    void onStatus(const QString &msg);
    void onFarmLog(const QString &line);
    void onFarmStats(const DeviceFarm::Stats &s);
    void onModbusLog(const QString &line);
    void onUdpLog(const QString &line);
    void onAoGenerated();                 // 从站定时取 AO：按当前波形算一个值

private:
    enum class Mode { TcpPush = 0, MqttFarm, ModbusRtu, ModbusTcp, UdpPush, UdpMultiPush };

    void buildUi();
    void clearBackend();                  // 停掉并释放当前模式后端
    bool startTcpPush();
    bool startMqttFarm();
    bool startModbus(bool mbap);
    bool startUdpPush();
    bool startUdpMultiPush();             // 多端口：每端口 1 通道，默认 9001-9010
    void setRunningUi(bool running);
    void appendLog(const QString &line);
    qint64 waveSample();                  // GUI 波形采样（给 Modbus 从站 AO 用）

    Ui::MainWindow *ui;
    SimulatorCore *m_core;

    // 三种后端互斥，同一时刻只有一个在跑
    DeviceFarm *m_farm = nullptr;
    ModbusSlaveServer *m_slave = nullptr;
    UdpPublisher *m_udp = nullptr;

    Mode m_mode = Mode::TcpPush;
    bool m_running = false;
    QElapsedTimer m_waveClock;

    // ---- 通用控件 ----
    QComboBox *m_modeCombo = nullptr;
    QSpinBox *m_port = nullptr;
    QSpinBox *m_interval = nullptr;
    QComboBox *m_wave = nullptr;
    QComboBox *m_fault = nullptr;
    QSpinBox *m_slaveId = nullptr;
    QPushButton *m_btnStart = nullptr;
    QPushButton *m_btnStop = nullptr;
    QLabel *m_lblClients = nullptr;
    QLabel *m_lblFrames = nullptr;
    QLabel *m_lblBad = nullptr;
    QListWidget *m_log = nullptr;

    // ---- MQTT 农场参数 ----
    QLineEdit *m_brokerHost = nullptr;
    QSpinBox *m_brokerPort = nullptr;
    QSpinBox *m_devices = nullptr;

    // ---- UDP 推流参数 ----
    QLineEdit *m_udpTarget = nullptr;
    QSpinBox *m_udpPort = nullptr;
    QSpinBox *m_udpChannels = nullptr;
    QCheckBox *m_udpBundle = nullptr;

    // ---- UDP 多端口推流参数（每端口 1 通道）----
    QLineEdit *m_udpMTarget = nullptr;
    QSpinBox  *m_udpMBasePort = nullptr;
    QSpinBox  *m_udpMCount = nullptr;

    // ---- 各模式参数容器（按模式互斥显示）----
    QWidget *m_panelTcp = nullptr;
    QWidget *m_panelMqtt = nullptr;
    QWidget *m_panelModbus = nullptr;
    QWidget *m_panelUdp = nullptr;
    QWidget *m_panelUdpMulti = nullptr;

    qint64 m_frames = 0;                  // 统一统计：已发帧/请求
    qint64 m_bad = 0;                     // 统一统计：坏帧
};
#endif // MAINWINDOW_H
