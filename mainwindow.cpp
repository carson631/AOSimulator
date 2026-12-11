#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "modbusslaveserver.h"
#include "udppublisher.h"

#include <QComboBox>
#include <QCheckBox>
#include <QRandomGenerator>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QTime>
#include <QVBoxLayout>
#include <QWidget>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
    , m_core(new SimulatorCore(this))
    , m_udp(new UdpPublisher(this))
{
    ui->setupUi(this);          // Qt Creator 模板自带的菜单栏/状态栏壳
    buildUi();
    m_waveClock.start();

    connect(m_udp, &UdpPublisher::log, this, &MainWindow::onUdpLog);

    connect(m_core, &SimulatorCore::statusMessage, this, &MainWindow::onStatus);
    connect(m_core, &SimulatorCore::clientCountChanged, this, [this](int n) {
        m_lblClients->setText(QString::number(n));
        appendLog(QStringLiteral("客户端数: %1").arg(n));
    });
    connect(m_core, &SimulatorCore::frameSent, this, [this](const QByteArray &frame) {
        // 高频路径只刷计数，不写日志，避免 10ms 压测时列表撑爆
        m_lblFrames->setText(QString::number(m_core->framesSent()));
        m_lblBad->setText(QString::number(m_core->badFramesSent()));
        if (m_core->badFramesSent() > 0 && m_lblBad->property("lastLogged").toLongLong()
                != m_core->badFramesSent()) {
            m_lblBad->setProperty("lastLogged", m_core->badFramesSent());
            appendLog(QStringLiteral("注入坏帧: %1")
                          .arg(QString::fromLatin1(frame.left(24).toHex(' '))));
        }
    });
}

MainWindow::~MainWindow()
{
    clearBackend();
    delete ui;
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);

    // ---- 模式选择 ----
    auto *modeRow = new QHBoxLayout;
    modeRow->addWidget(new QLabel(QStringLiteral("工作模式")));
    m_modeCombo = new QComboBox;
    m_modeCombo->setObjectName("comboMode");
    m_modeCombo->addItem(QStringLiteral("1 · TCP 推流（Modbus RTU 帧）"),
                         static_cast<int>(Mode::TcpPush));
    m_modeCombo->addItem(QStringLiteral("2 · MQTT 设备农场"),
                         static_cast<int>(Mode::MqttFarm));
    m_modeCombo->addItem(QStringLiteral("3 · Modbus RTU 从站（RTU over TCP）"),
                         static_cast<int>(Mode::ModbusRtu));
    m_modeCombo->addItem(QStringLiteral("4 · Modbus TCP 从站（MBAP）"),
                         static_cast<int>(Mode::ModbusTcp));
    m_modeCombo->addItem(QStringLiteral("5 · UDP 多通道推流（SEQ 二进制帧）"),
                         static_cast<int>(Mode::UdpPush));
    m_modeCombo->addItem(QStringLiteral("6 · UDP 多端口推流（每端口 1 通道）"),
                         static_cast<int>(Mode::UdpMultiPush));
    modeRow->addWidget(m_modeCombo, 1);
    root->addLayout(modeRow);

    // ---- 面板 1：TCP 推流 ----
    m_panelTcp = new QWidget;
    auto *tcpForm = new QFormLayout(m_panelTcp);
    m_port = new QSpinBox;
    m_port->setObjectName("spinPort");
    m_port->setRange(1024, 65535);
    m_port->setValue(9000);
    m_interval = new QSpinBox;
    m_interval->setObjectName("spinInterval");
    m_interval->setRange(10, 5000);
    m_interval->setValue(200);
    m_interval->setSuffix(QStringLiteral(" ms/帧"));
    m_slaveId = new QSpinBox;
    m_slaveId->setObjectName("spinSlaveId");
    m_slaveId->setRange(1, 247);
    m_slaveId->setValue(1);
    m_wave = new QComboBox;
    m_wave->setObjectName("comboWave");
    m_wave->addItem(QStringLiteral("恒值 2048"),       static_cast<int>(WaveMode::Constant));
    m_wave->addItem(QStringLiteral("正弦（昼夜光照）"), static_cast<int>(WaveMode::Sine));
    m_wave->addItem(QStringLiteral("阶跃（开关灯）"),   static_cast<int>(WaveMode::Step));
    m_wave->addItem(QStringLiteral("正弦+噪声"),       static_cast<int>(WaveMode::Noise));
    m_wave->setCurrentIndex(m_wave->findData(static_cast<int>(WaveMode::Sine)));  // 默认正弦
    m_fault = new QComboBox;
    m_fault->setObjectName("comboFault");
    m_fault->addItem(QStringLiteral("无（正常发帧）"),     static_cast<int>(FaultMode::None));
    m_fault->addItem(QStringLiteral("半包（一帧拆两次）"), static_cast<int>(FaultMode::HalfPacket));
    m_fault->addItem(QStringLiteral("粘包（3帧并一包）"), static_cast<int>(FaultMode::Sticky));
    m_fault->addItem(QStringLiteral("垃圾前缀（5字节）"), static_cast<int>(FaultMode::Garbage));
    m_fault->addItem(QStringLiteral("坏 CRC 帧"),         static_cast<int>(FaultMode::BadCrc));
    tcpForm->addRow(QStringLiteral("监听端口"), m_port);
    tcpForm->addRow(QStringLiteral("发送间隔"), m_interval);
    tcpForm->addRow(QStringLiteral("从站地址"), m_slaveId);
    tcpForm->addRow(QStringLiteral("波形模式"), m_wave);
    tcpForm->addRow(QStringLiteral("坏帧注入"), m_fault);
    root->addWidget(m_panelTcp);

    // ---- 面板 2：MQTT 农场 ----
    m_panelMqtt = new QWidget;
    auto *mqttForm = new QFormLayout(m_panelMqtt);
    m_brokerHost = new QLineEdit(QStringLiteral("192.168.5.50"));
    m_brokerHost->setObjectName("editBrokerHost");
    m_brokerPort = new QSpinBox;
    m_brokerPort->setObjectName("spinBrokerPort");
    m_brokerPort->setRange(1, 65535);
    m_brokerPort->setValue(1883);
    m_devices = new QSpinBox;
    m_devices->setObjectName("spinDevices");
    m_devices->setRange(1, 32);
    m_devices->setValue(3);
    auto *mqttInterval = new QSpinBox;
    mqttInterval->setObjectName("spinMqttInterval");
    mqttInterval->setRange(20, 60000);
    mqttInterval->setValue(200);
    mqttInterval->setSuffix(QStringLiteral(" ms"));
    mqttForm->addRow(QStringLiteral("Broker"), m_brokerHost);
    mqttForm->addRow(QStringLiteral("端口"), m_brokerPort);
    mqttForm->addRow(QStringLiteral("设备数"), m_devices);
    mqttForm->addRow(QStringLiteral("上报间隔"), mqttInterval);
    root->addWidget(m_panelMqtt);
    m_panelMqtt->setProperty("interval", QVariant::fromValue<QObject *>(mqttInterval));
    m_panelMqtt->hide();

    // ---- 面板 3/4：Modbus 从站 ----
    m_panelModbus = new QWidget;
    auto *mbForm = new QFormLayout(m_panelModbus);
    // 端口/间隔/从站地址/波形复用 TCP 面板的同名控件指针，但控件只能有一个父；
    // 因此这里另建一组独立控件，objectName 带 Mb 前缀。
    auto *mbPort = new QSpinBox;
    mbPort->setObjectName("spinMbPort");
    mbPort->setRange(1024, 65535);
    // 端口默认值随工作模式联动：3 · RTU over TCP → 9502，4 · Modbus TCP(MBAP) → 9503
    mbPort->setValue(9502);
    mbPort->setToolTip(QStringLiteral("RTU over TCP 默认 9502，Modbus TCP(MBAP) 默认 9503；"
                                      "切换工作模式会自动改，手填过的值不会被覆盖"));
    auto *mbSlaveId = new QSpinBox;
    mbSlaveId->setObjectName("spinMbSlaveId");
    mbSlaveId->setRange(1, 247);
    mbSlaveId->setValue(1);
    auto *mbInterval = new QSpinBox;
    mbInterval->setObjectName("spinMbInterval");
    mbInterval->setRange(20, 5000);
    mbInterval->setValue(200);
    mbInterval->setSuffix(QStringLiteral(" ms"));
    auto *mbWave = new QComboBox;
    mbWave->setObjectName("comboMbWave");
    mbWave->addItem(QStringLiteral("恒值 2048"),       static_cast<int>(WaveMode::Constant));
    mbWave->addItem(QStringLiteral("正弦（昼夜光照）"), static_cast<int>(WaveMode::Sine));
    mbWave->addItem(QStringLiteral("阶跃（开关灯）"),   static_cast<int>(WaveMode::Step));
    mbWave->addItem(QStringLiteral("正弦+噪声"),       static_cast<int>(WaveMode::Noise));
    mbWave->setCurrentIndex(mbWave->findData(static_cast<int>(WaveMode::Sine)));  // 默认正弦
    mbForm->addRow(QStringLiteral("监听端口"), mbPort);
    mbForm->addRow(QStringLiteral("从站地址"), mbSlaveId);
    mbForm->addRow(QStringLiteral("AO 刷新"), mbInterval);
    mbForm->addRow(QStringLiteral("波形模式"), mbWave);
    root->addWidget(m_panelModbus);
    m_panelModbus->hide();

    // 保存 Modbus 面板控件指针（通过一个动态属性取回，避免头文件再声明一堆成员）
    m_panelModbus->setProperty("port",   QVariant::fromValue<QObject *>(mbPort));
    m_panelModbus->setProperty("slaveId",QVariant::fromValue<QObject *>(mbSlaveId));
    m_panelModbus->setProperty("interval",QVariant::fromValue<QObject *>(mbInterval));
    m_panelModbus->setProperty("wave",   QVariant::fromValue<QObject *>(mbWave));

    // ---- 面板 5：UDP 多通道推流 ----
    m_panelUdp = new QWidget;
    auto *udpForm = new QFormLayout(m_panelUdp);
    m_udpTarget = new QLineEdit(QStringLiteral("127.0.0.1"));
    m_udpTarget->setObjectName("udpTarget");
    m_udpPort = new QSpinBox;
    m_udpPort->setObjectName("spinUdpPort");
    m_udpPort->setRange(1024, 65535);
    m_udpPort->setValue(9001);
    m_udpChannels = new QSpinBox;
    m_udpChannels->setObjectName("spinUdpChannels");
    m_udpChannels->setRange(1, 8);
    m_udpChannels->setValue(8);
    m_udpBundle = new QCheckBox(QStringLiteral("合并包（一包 8 帧，默认开）"));
    m_udpBundle->setObjectName("checkUdpBundle");
    m_udpBundle->setChecked(true);
    auto *udpWave = new QComboBox;
    udpWave->setObjectName("comboUdpWave");
    udpWave->addItem(QStringLiteral("恒值"),       static_cast<int>(UdpPublisher::Wave::Constant));
    udpWave->addItem(QStringLiteral("正弦（昼夜）"), static_cast<int>(UdpPublisher::Wave::Sine));
    udpWave->addItem(QStringLiteral("阶跃（开关灯）"), static_cast<int>(UdpPublisher::Wave::Step));
    udpWave->addItem(QStringLiteral("噪声"),       static_cast<int>(UdpPublisher::Wave::Noise));
    udpWave->setCurrentIndex(udpWave->findData(static_cast<int>(UdpPublisher::Wave::Sine)));  // 默认正弦
    auto *udpInterval = new QSpinBox;
    udpInterval->setObjectName("spinUdpInterval");
    udpInterval->setRange(10, 5000);
    udpInterval->setValue(100);
    udpInterval->setSuffix(QStringLiteral(" ms"));
    udpForm->addRow(QStringLiteral("目标 IP"), m_udpTarget);
    udpForm->addRow(QStringLiteral("目标端口"), m_udpPort);
    udpForm->addRow(QStringLiteral("通道数"), m_udpChannels);
    udpForm->addRow(QStringLiteral("打包方式"), m_udpBundle);
    udpForm->addRow(QStringLiteral("波形模式"), udpWave);
    udpForm->addRow(QStringLiteral("发送间隔"), udpInterval);
    root->addWidget(m_panelUdp);
    m_panelUdp->hide();
    m_panelUdp->setProperty("wave",     QVariant::fromValue<QObject *>(udpWave));
    m_panelUdp->setProperty("interval", QVariant::fromValue<QObject *>(udpInterval));

    // ---- 面板 6：UDP 多端口推流（每端口 1 通道，默认 9001-9010）----
    m_panelUdpMulti = new QWidget;
    auto *udpMForm = new QFormLayout(m_panelUdpMulti);
    m_udpMTarget = new QLineEdit(QStringLiteral("127.0.0.1"));
    m_udpMTarget->setObjectName("udpMTarget");
    m_udpMBasePort = new QSpinBox;
    m_udpMBasePort->setObjectName("spinUdpBasePort");
    m_udpMBasePort->setRange(1024, 65500);
    m_udpMBasePort->setValue(9001);
    m_udpMCount = new QSpinBox;
    m_udpMCount->setObjectName("spinUdpPortCount");
    m_udpMCount->setRange(2, 32);
    m_udpMCount->setValue(10);
    m_udpMCount->setSuffix(QStringLiteral(" 个"));
    auto *udpMWave = new QComboBox;
    udpMWave->setObjectName("comboUdpMWave");
    udpMWave->addItem(QStringLiteral("恒值"),       static_cast<int>(UdpPublisher::Wave::Constant));
    udpMWave->addItem(QStringLiteral("正弦（昼夜）"), static_cast<int>(UdpPublisher::Wave::Sine));
    udpMWave->addItem(QStringLiteral("阶跃（开关灯）"), static_cast<int>(UdpPublisher::Wave::Step));
    udpMWave->addItem(QStringLiteral("噪声"),       static_cast<int>(UdpPublisher::Wave::Noise));
    udpMWave->setCurrentIndex(udpMWave->findData(static_cast<int>(UdpPublisher::Wave::Sine)));
    auto *udpMInterval = new QSpinBox;
    udpMInterval->setObjectName("spinUdpMInterval");
    udpMInterval->setRange(10, 5000);
    udpMInterval->setValue(100);
    udpMInterval->setSuffix(QStringLiteral(" ms"));
    udpMForm->addRow(QStringLiteral("目标 IP"), m_udpMTarget);
    udpMForm->addRow(QStringLiteral("起始端口"), m_udpMBasePort);
    udpMForm->addRow(QStringLiteral("端口数"), m_udpMCount);
    udpMForm->addRow(QStringLiteral("波形模式"), udpMWave);
    udpMForm->addRow(QStringLiteral("发送间隔"), udpMInterval);
    auto *udpHint = new QLabel(QStringLiteral(
        "每个端口独立一个 socket、只发 1 个通道（ch=0）；<br>"
        "序号按端口各自递增、ts 由同一毫秒时钟给出 → 收端可并排画。"));
    udpHint->setWordWrap(true);
    udpMForm->addRow(QString(), udpHint);
    root->addWidget(m_panelUdpMulti);
    m_panelUdpMulti->hide();
    m_panelUdpMulti->setProperty("wave",     QVariant::fromValue<QObject *>(udpMWave));
    m_panelUdpMulti->setProperty("interval", QVariant::fromValue<QObject *>(udpMInterval));

    // ---- 启动/停止 ----
    auto *btns = new QHBoxLayout;
    m_btnStart = new QPushButton(QStringLiteral("启动"));
    m_btnStart->setObjectName("btnStart");
    m_btnStop = new QPushButton(QStringLiteral("停止"));
    m_btnStop->setObjectName("btnStop");
    m_btnStop->setEnabled(false);
    btns->addWidget(m_btnStart);
    btns->addWidget(m_btnStop);
    root->addLayout(btns);

    // ---- 统计 ----
    auto *stats = new QHBoxLayout;
    m_lblClients = new QLabel("0");
    m_lblClients->setObjectName("lblClients");
    m_lblFrames = new QLabel("0");
    m_lblFrames->setObjectName("lblFrames");
    m_lblBad = new QLabel("0");
    m_lblBad->setObjectName("lblBad");
    stats->addWidget(new QLabel(QStringLiteral("客户端:")));
    stats->addWidget(m_lblClients);
    stats->addStretch();
    stats->addWidget(new QLabel(QStringLiteral("已发布:")));
    stats->addWidget(m_lblFrames);
    stats->addStretch();
    stats->addWidget(new QLabel(QStringLiteral("坏帧/缓存:")));
    stats->addWidget(m_lblBad);
    root->addLayout(stats);

    m_log = new QListWidget;
    m_log->setObjectName("listLog");
    root->addWidget(m_log, /*stretch*/ 1);

    setCentralWidget(central);
    setWindowTitle(QStringLiteral("AOSimulator — 光照采集模拟器（TCP / MQTT / Modbus）"));
    resize(520, 640);

    // 初始化就把下拉当前值同步给核心（activated 只在用户操作时触发）
    m_core->setWaveform(static_cast<WaveMode>(m_wave->currentData().toInt()));
    m_core->setFaultMode(static_cast<FaultMode>(m_fault->currentData().toInt()));
    m_core->setSlaveId(static_cast<quint8>(m_slaveId->value()));

    connect(m_btnStart, &QPushButton::clicked, this, &MainWindow::onStart);
    connect(m_btnStop, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::activated),
            this, &MainWindow::onModeChanged);
    connect(m_wave, &QComboBox::activated, this, [this](int idx) {
        m_core->setWaveform(static_cast<WaveMode>(m_wave->itemData(idx).toInt()));
    });
    connect(m_fault, &QComboBox::activated, this, [this](int idx) {
        m_core->setFaultMode(static_cast<FaultMode>(m_fault->itemData(idx).toInt()));
    });
}

void MainWindow::onModeChanged(int)
{
    if (m_running) {
        appendLog(QStringLiteral("请先停止当前模式，再切换"));
        m_modeCombo->setCurrentIndex(static_cast<int>(m_mode));
        return;
    }
    m_mode = static_cast<Mode>(m_modeCombo->currentData().toInt());
    m_panelTcp->hide();
    m_panelMqtt->hide();
    m_panelModbus->hide();
    m_panelUdp->hide();
    m_panelUdpMulti->hide();
    switch (m_mode) {
    case Mode::TcpPush:  m_panelTcp->show(); break;
    case Mode::MqttFarm: m_panelMqtt->show(); break;
    case Mode::ModbusRtu:
    case Mode::ModbusTcp:
        m_panelModbus->show();
        // 端口跟着链路走：RTU over TCP = 9502，MBAP = 9503。
        // 只在当前值仍是某个默认值时才切，用户手填过的端口不动。
        if (auto *portw = qobject_cast<QSpinBox *>(
                m_panelModbus->property("port").value<QObject *>())) {
            const int want = (m_mode == Mode::ModbusTcp) ? 9503 : 9502;
            const int now  = portw->value();
            if (now == 9502 || now == 9503)
                portw->setValue(want);
        }
        break;
    case Mode::UdpPush:  m_panelUdp->show(); break;
    case Mode::UdpMultiPush: m_panelUdpMulti->show(); break;
    }
}

void MainWindow::selectMode(int mode)
{
    // 下拉编号从 1 起（1 · TCP 推流 … 6 · UDP 多端口），itemData 是 Mode 枚举 0~5
    const int want = mode - 1;
    for (int i = 0; i < m_modeCombo->count(); ++i) {
        if (m_modeCombo->itemData(i).toInt() != want)
            continue;
        m_modeCombo->setCurrentIndex(i);
        onModeChanged(i);
        return;
    }
}

void MainWindow::onStart()
{
    bool ok = false;
    switch (m_mode) {
    case Mode::TcpPush:  ok = startTcpPush(); break;
    case Mode::MqttFarm: ok = startMqttFarm(); break;
    case Mode::ModbusRtu: ok = startModbus(false); break;
    case Mode::ModbusTcp: ok = startModbus(true); break;
    case Mode::UdpPush:  ok = startUdpPush(); break;
    case Mode::UdpMultiPush: ok = startUdpMultiPush(); break;
    }
    if (ok) {
        m_running = true;
        setRunningUi(true);
    }
}

bool MainWindow::startTcpPush()
{
    m_core->setWaveform(static_cast<WaveMode>(m_wave->currentData().toInt()));
    m_core->setFaultMode(static_cast<FaultMode>(m_fault->currentData().toInt()));
    m_core->setSlaveId(static_cast<quint8>(m_slaveId->value()));
    m_core->start(static_cast<quint16>(m_port->value()), m_interval->value());
    if (!m_core->isRunning())
        return false;
    m_frames = 0;
    m_bad = 0;
    appendLog(QStringLiteral("TCP 推流已启动（Modbus RTU 帧，从站=%1）").arg(m_slaveId->value()));
    return true;
}

bool MainWindow::startMqttFarm()
{
    DeviceFarm::Config cfg;
    cfg.host = m_brokerHost->text().trimmed();
    cfg.port = static_cast<quint16>(m_brokerPort->value());
    cfg.devices = m_devices->value();
    auto *mqttInt = qobject_cast<QSpinBox *>(m_panelMqtt->property("interval").value<QObject *>());
    cfg.intervalMs = mqttInt ? mqttInt->value() : 200;

    m_farm = new DeviceFarm(cfg, this);
    connect(m_farm, &DeviceFarm::log, this, &MainWindow::onFarmLog);
    connect(m_farm, &DeviceFarm::statsReady, this, &MainWindow::onFarmStats);
    m_farm->start();
    m_frames = 0;
    m_bad = 0;
    appendLog(QStringLiteral("MQTT 设备农场已启动（%1 台 → %2:%3）")
                  .arg(cfg.devices).arg(cfg.host).arg(cfg.port));
    return true;
}

bool MainWindow::startModbus(bool mbap)
{
    auto *portw   = qobject_cast<QSpinBox *>(m_panelModbus->property("port").value<QObject *>());
    auto *slavew  = qobject_cast<QSpinBox *>(m_panelModbus->property("slaveId").value<QObject *>());
    auto *intw    = qobject_cast<QSpinBox *>(m_panelModbus->property("interval").value<QObject *>());
    auto *wavew   = qobject_cast<QComboBox *>(m_panelModbus->property("wave").value<QObject *>());

    ModbusSlaveServer::Config cfg;
    cfg.port = static_cast<quint16>(portw->value());
    cfg.slaveId = static_cast<quint8>(slavew->value());
    cfg.intervalMs = intw->value();
    cfg.mbap = mbap;

    m_slave = new ModbusSlaveServer(cfg, this);
    connect(m_slave, &ModbusSlaveServer::log, this, &MainWindow::onModbusLog);

    // AO 值源：按 Modbus 面板的波形下拉算（waveSample 内部读同一个下拉）
    Q_UNUSED(wavew);
    m_slave->setAoOverride([this]() -> quint16 {
        return static_cast<quint16>(waveSample());
    });

    if (!m_slave->listen()) {
        m_slave->deleteLater();
        m_slave = nullptr;
        return false;
    }
    m_frames = 0;
    m_bad = 0;
    return true;
}


bool MainWindow::startUdpPush()
{
    auto *wavew = qobject_cast<QComboBox *>(m_panelUdp->property("wave").value<QObject *>());
    auto *intw  = qobject_cast<QSpinBox *>(m_panelUdp->property("interval").value<QObject *>());
    m_udp->setPortCount(1);              // 从"多端口"切回来时必须复位，否则会按端口数发
    m_udp->setChannels(m_udpChannels->value());
    m_udp->setWave(wavew ? static_cast<UdpPublisher::Wave>(wavew->currentData().toInt())
                         : UdpPublisher::Wave::Constant);
    m_udp->setBundle(m_udpBundle->isChecked());
    m_udp->setSlaveId(m_slaveId->value());

    const bool ok = m_udp->start(m_udpTarget->text().trimmed(),
                                 static_cast<quint16>(m_udpPort->value()),
                                 intw ? intw->value() : 100);
    if (!ok) return false;
    m_frames = 0;
    m_bad = 0;
    appendLog(QStringLiteral("UDP 多通道推流已启动 → %1:%2（%3 通道）")
                  .arg(m_udpTarget->text().trimmed()).arg(m_udpPort->value())
                  .arg(m_udpChannels->value()));
    // UDP 无回执，用定时器刷发送计数（publisher 自己按 tick 发，这里只统计显示）
    auto *statTimer = new QTimer(m_udp);
    connect(statTimer, &QTimer::timeout, m_udp, [this]() {
        m_lblFrames->setText(QString::number(m_udp->fieldsSent()));
    });
    statTimer->setInterval(500);
    statTimer->start();
    return true;
}

void MainWindow::onUdpLog(const QString &line)
{
    appendLog(line);
}

// 多端口：从起始端口起连续 N 个端口，每端口只发 1 个通道（ch 恒 0）。
// 与「UDP 多通道」的区别是收端要绑 N 个 socket —— AOMonitor 的「UDP多端口」数据源
// 就是按端口分流的：一个端口 = 一路采集，端口号即通道号。
bool MainWindow::startUdpMultiPush()
{
    auto *wavew = qobject_cast<QComboBox *>(m_panelUdpMulti->property("wave").value<QObject *>());
    auto *intw  = qobject_cast<QSpinBox *>(m_panelUdpMulti->property("interval").value<QObject *>());

    m_udp->setPortCount(m_udpMCount->value());
    m_udp->setWave(wavew ? static_cast<UdpPublisher::Wave>(wavew->currentData().toInt())
                         : UdpPublisher::Wave::Constant);

    const quint16 base = static_cast<quint16>(m_udpMBasePort->value());
    if (!m_udp->start(m_udpMTarget->text().trimmed(), base, intw ? intw->value() : 100))
        return false;

    m_frames = 0;
    m_bad = 0;
    appendLog(QStringLiteral("UDP 多端口推流已启动 → %1:%2~%3（%4 端口，每端口 1 通道）")
                  .arg(m_udpMTarget->text().trimmed())
                  .arg(base).arg(quint32(base) + quint32(m_udpMCount->value()) - 1u)
                  .arg(m_udpMCount->value()));

    // UDP 无回执：只按定时器把发送计数刷到界面上
    auto *statTimer = new QTimer(m_udp);
    connect(statTimer, &QTimer::timeout, m_udp, [this]() {
        m_lblFrames->setText(QString::number(m_udp->fieldsSent()));
    });
    statTimer->setInterval(500);
    statTimer->start();
    return true;
}

qint64 MainWindow::waveSample()
{
    const qint64 t = m_waveClock.elapsed();
    auto *wavew = qobject_cast<QComboBox *>(m_panelModbus->property("wave").value<QObject *>());
    const WaveMode wave = wavew ? static_cast<WaveMode>(wavew->currentData().toInt())
                                : WaveMode::Sine;
    switch (wave) {
    case WaveMode::Constant: return 2048;
    case WaveMode::Sine:     return 2048 + qRound64(2047.0 * qSin(2.0 * 3.141592653589793 * (t % 10000) / 10000.0));
    case WaveMode::Step:     return ((t / 5000) % 2 == 0) ? 500 : 3500;
    case WaveMode::Noise:    return qBound<qint64>(qint64(0), qint64(2048) + QRandomGenerator::global()->bounded(-100, 101), qint64(4095));
    }
    return 2048;
}

void MainWindow::onStop()
{
    clearBackend();
    m_running = false;
    setRunningUi(false);
    m_lblClients->setText("0");
    m_lblFrames->setText("0");
    m_lblBad->setText("0");
}

void MainWindow::clearBackend()
{
    if (m_core && m_core->isRunning())
        m_core->stop();
    if (m_farm) {
        m_farm->stop();
        m_farm->deleteLater();
        m_farm = nullptr;
    }
    if (m_slave) {
        m_slave->stop();
        m_slave->deleteLater();
        m_slave = nullptr;
    }
    if (m_udp && m_udp->isRunning())
        m_udp->stop();
}

void MainWindow::setRunningUi(bool running)
{
    m_port->setEnabled(!running);
    m_interval->setEnabled(!running);
    m_slaveId->setEnabled(!running);
    m_brokerHost->setEnabled(!running);
    m_brokerPort->setEnabled(!running);
    m_devices->setEnabled(!running);
    m_modeCombo->setEnabled(!running);
    m_btnStart->setEnabled(!running);
    m_btnStop->setEnabled(running);
    m_fault->setEnabled(!running);
    m_wave->setEnabled(!running);
    for (QWidget *panel : {m_panelTcp, m_panelMqtt, m_panelModbus, m_panelUdp}) {
        for (QObject *o : panel->children()) {
            if (auto *w = qobject_cast<QWidget *>(o)) w->setEnabled(!running);
        }
    }
}

void MainWindow::onStatus(const QString &msg)
{
    appendLog(msg);
    statusBar()->showMessage(msg);
}

void MainWindow::onFarmLog(const QString &line)
{
    appendLog(line);
}

void MainWindow::onFarmStats(const DeviceFarm::Stats &s)
{
    m_lblClients->setText(QStringLiteral("%1/%2").arg(s.up).arg(s.total));
    m_lblFrames->setText(QString::number(s.published));
    m_lblBad->setText(QString::number(s.cached));
}

void MainWindow::onModbusLog(const QString &line)
{
    appendLog(line);
}

void MainWindow::onAoGenerated()
{
    // 预留：外部定时源，本版本 AO 通过 setAoOverride 拉取，无需推
}

void MainWindow::appendLog(const QString &line)
{
    m_log->addItem(QStringLiteral("[%1] %2")
                       .arg(QTime::currentTime().toString("hh:mm:ss"), line));
    m_log->scrollToBottom();
    if (m_log->count() > 500)          // 防止长时间跑把列表撑爆
        delete m_log->takeItem(0);
}
