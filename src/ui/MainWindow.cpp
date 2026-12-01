#include "ui/MainWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

#include "core/DataStore.h"
#include "core/Recorder.h"
#include "link/DeviceLink.h"
#include "protocol/PlaceholderProtocol.h"
#include "ui/LogModel.h"
#include "ui/PlotWidget.h"

namespace {
constexpr int kUiTickMs = 33;          // ~30 fps 刷新曲线
constexpr int kMaxRawLines = 5000;
constexpr int kMaxRawBytesPerLine = 256;
constexpr int kMaxErrLogPerSec = 10;

QString humanBytes(qint64 n)
{
    if (n < 1024) return QStringLiteral("%1 B").arg(n);
    if (n < 1024 * 1024) return QStringLiteral("%1 KB").arg(n / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(n / 1024.0 / 1024.0, 0, 'f', 2);
}

QString csvEscape(const QString &s)
{
    if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"')) && !s.contains(QLatin1Char('\n')))
        return s;
    QString t = s;
    t.replace(QStringLiteral("\""), QStringLiteral("\"\""));
    return QLatin1Char('"') + t + QLatin1Char('"');
}

QString defaultRecordDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("CRdSHost"));
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QString::fromUtf8("CRdS 上位机"));

    m_store = new DataStore(200000, this);
    m_recorder = new Recorder(this);
    m_logModel = new LogModel(100000, this);
    m_logProxy = new LogFilterProxy(this);
    m_logProxy->setSourceModel(m_logModel);

    // ---- 通信层放到工作线程 ----
    m_linkThread = new QThread(this);
    m_linkThread->setObjectName(QStringLiteral("DeviceLinkThread"));
    auto *protocol = new PlaceholderProtocol;     // 正式协议定稿后换成新的 IProtocol 子类
    m_link = new DeviceLink(protocol);
    m_link->moveToThread(m_linkThread);
    connect(m_linkThread, &QThread::finished, m_link, &QObject::deleteLater);

    connect(m_link, &DeviceLink::connectionChanged, this, &MainWindow::onConnectionChanged);
    connect(m_link, &DeviceLink::linkClosed, this, &MainWindow::onLinkClosed);
    connect(m_link, &DeviceLink::dataStall, this, &MainWindow::onDataStall);
    connect(m_link, &DeviceLink::rawData, this, &MainWindow::onRawData);
    connect(m_link, &DeviceLink::rxBytes, this, &MainWindow::onRxBytes);
    connect(m_link, &DeviceLink::localLog, this, &MainWindow::onLogEntry);
    connect(protocol, &IProtocol::dataFrame, this, &MainWindow::onDataFrame);
    connect(protocol, &IProtocol::logEntry, this, &MainWindow::onLogEntry);
    connect(protocol, &IProtocol::frameError, this, &MainWindow::onFrameError);

    // ---- 界面 ----
    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(buildConnectionBar());

    auto *tabs = new QTabWidget(central);
    tabs->addTab(buildPlotTab(), QString::fromUtf8("实时曲线"));
    tabs->addTab(buildLogTab(), QString::fromUtf8("日志"));
    tabs->addTab(buildRawTab(), QString::fromUtf8("原始报文"));
    layout->addWidget(tabs, 1);
    setCentralWidget(central);
    buildStatusBar();

    connect(m_store, &DataStore::channelCountChanged, this, &MainWindow::rebuildChannelTable);

    m_uiTimer = new QTimer(this);
    m_uiTimer->setInterval(kUiTickMs);
    connect(m_uiTimer, &QTimer::timeout, this, &MainWindow::onUiTick);
    m_uiTimer->start();
    m_rateTimer.start();

    loadSettings();
    m_linkThread->start();   // 界面建好后再启动通信线程
    addLocalLog(LogLevel::Info, QString::fromUtf8("启动，协议: %1").arg(protocol->name()));
}

MainWindow::~MainWindow()
{
    m_recorder->stop();
    DeviceLink *link = m_link;
    QMetaObject::invokeMethod(link, [link] { link->closeLink(); }, Qt::BlockingQueuedConnection);
    m_linkThread->quit();
    m_linkThread->wait();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveSettings();
    QMainWindow::closeEvent(event);
}

// ============================ 界面构建 ============================

QWidget *MainWindow::buildConnectionBar()
{
    auto *box = new QGroupBox(QString::fromUtf8("连接"));
    auto *h = new QHBoxLayout(box);

    m_modeCombo = new QComboBox;
    m_modeCombo->addItem(QString::fromUtf8("TCP 客户端"), int(DeviceLink::TcpClient));
    m_modeCombo->addItem(QStringLiteral("UDP"), int(DeviceLink::Udp));
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onModeChanged);

    m_hostEdit = new QLineEdit(QStringLiteral("127.0.0.1"));
    m_hostEdit->setPlaceholderText(QString::fromUtf8("设备 IP / 主机名"));
    m_hostEdit->setMinimumWidth(140);

    m_portSpin = new QSpinBox;
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(9000);

    m_localPortLabel = new QLabel(QString::fromUtf8("本地端口"));
    m_localPortSpin = new QSpinBox;
    m_localPortSpin->setRange(0, 65535);
    m_localPortSpin->setValue(9001);
    m_localPortSpin->setToolTip(QString::fromUtf8("UDP 模式下上位机监听的端口，0 表示随机"));

    m_connectBtn = new QPushButton(QString::fromUtf8("连接"));
    m_connectBtn->setMinimumWidth(80);
    connect(m_connectBtn, &QPushButton::clicked, this, &MainWindow::onConnectClicked);

    m_recordDirEdit = new QLineEdit(defaultRecordDir());
    m_recordDirEdit->setMinimumWidth(200);
    m_browseBtn = new QPushButton(QStringLiteral("..."));
    m_browseBtn->setFixedWidth(30);
    connect(m_browseBtn, &QPushButton::clicked, this, &MainWindow::onBrowseRecordDir);
    m_recordBtn = new QPushButton(QString::fromUtf8("开始录制"));
    m_recordBtn->setCheckable(true);
    connect(m_recordBtn, &QPushButton::toggled, this, &MainWindow::onRecordToggled);

    h->addWidget(new QLabel(QString::fromUtf8("方式")));
    h->addWidget(m_modeCombo);
    h->addWidget(new QLabel(QString::fromUtf8("设备地址")));
    h->addWidget(m_hostEdit);
    h->addWidget(new QLabel(QString::fromUtf8("端口")));
    h->addWidget(m_portSpin);
    h->addWidget(m_localPortLabel);
    h->addWidget(m_localPortSpin);
    h->addWidget(m_connectBtn);
    h->addSpacing(20);
    h->addWidget(new QLabel(QString::fromUtf8("录制目录")));
    h->addWidget(m_recordDirEdit, 1);
    h->addWidget(m_browseBtn);
    h->addWidget(m_recordBtn);

    onModeChanged(0);
    return box;
}

QWidget *MainWindow::buildPlotTab()
{
    auto *splitter = new QSplitter(Qt::Horizontal);

    m_plot = new PlotWidget;
    m_plot->setStore(m_store);
    splitter->addWidget(m_plot);

    auto *side = new QWidget;
    auto *v = new QVBoxLayout(side);
    v->setContentsMargins(4, 0, 0, 0);

    auto *ctrl = new QGroupBox(QString::fromUtf8("显示"));
    auto *form = new QFormLayout(ctrl);

    m_windowSpin = new QDoubleSpinBox;
    m_windowSpin->setRange(0.05, 3600);
    m_windowSpin->setDecimals(2);
    m_windowSpin->setSuffix(QStringLiteral(" s"));
    m_windowSpin->setValue(m_plot->windowSeconds());
    connect(m_windowSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), m_plot, &PlotWidget::setWindowSeconds);
    connect(m_plot, &PlotWidget::windowSecondsChanged, this, [this](double s) {
        QSignalBlocker b(m_windowSpin);
        m_windowSpin->setValue(s);
    });
    form->addRow(QString::fromUtf8("时间窗口"), m_windowSpin);

    m_autoYCheck = new QCheckBox(QString::fromUtf8("Y 轴自动"));
    m_autoYCheck->setChecked(true);
    m_yMinSpin = new QDoubleSpinBox;
    m_yMaxSpin = new QDoubleSpinBox;
    for (QDoubleSpinBox *s : {m_yMinSpin, m_yMaxSpin}) {
        s->setRange(-1e9, 1e9);
        s->setDecimals(3);
        s->setEnabled(false);
    }
    m_yMinSpin->setValue(-10);
    m_yMaxSpin->setValue(10);
    auto applyY = [this] { m_plot->setYRange(m_yMinSpin->value(), m_yMaxSpin->value()); };
    connect(m_autoYCheck, &QCheckBox::toggled, this, [this, applyY](bool on) {
        m_yMinSpin->setEnabled(!on);
        m_yMaxSpin->setEnabled(!on);
        if (!on)
            applyY();
        m_plot->setAutoY(on);
    });
    connect(m_yMinSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, applyY);
    connect(m_yMaxSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, applyY);
    form->addRow(m_autoYCheck);
    form->addRow(QString::fromUtf8("Y 最小"), m_yMinSpin);
    form->addRow(QString::fromUtf8("Y 最大"), m_yMaxSpin);

    m_pauseBtn = new QPushButton(QString::fromUtf8("暂停"));
    m_pauseBtn->setCheckable(true);
    connect(m_pauseBtn, &QPushButton::toggled, m_plot, &PlotWidget::setPaused);
    connect(m_plot, &PlotWidget::pausedChanged, this, [this](bool p) {
        QSignalBlocker b(m_pauseBtn);
        m_pauseBtn->setChecked(p);
        m_pauseBtn->setText(p ? QString::fromUtf8("继续") : QString::fromUtf8("暂停"));
    });
    auto *clearBtn = new QPushButton(QString::fromUtf8("清空曲线"));
    connect(clearBtn, &QPushButton::clicked, this, [this] {
        m_store->clear();
        m_plot->setPaused(false);
    });
    auto *btnRow = new QHBoxLayout;
    btnRow->addWidget(m_pauseBtn);
    btnRow->addWidget(clearBtn);
    form->addRow(btnRow);
    v->addWidget(ctrl);

    auto *chBox = new QGroupBox(QString::fromUtf8("通道（勾选显示，双击名称可改名）"));
    auto *chLayout = new QVBoxLayout(chBox);
    m_channelTable = new QTableWidget(0, 3);
    m_channelTable->setHorizontalHeaderLabels({QString::fromUtf8("显示"), QString::fromUtf8("名称"), QString::fromUtf8("当前值")});
    m_channelTable->verticalHeader()->setVisible(false);
    m_channelTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_channelTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_channelTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_channelTable->setSelectionMode(QAbstractItemView::NoSelection);
    connect(m_channelTable, &QTableWidget::itemChanged, this, &MainWindow::onChannelItemChanged);
    chLayout->addWidget(m_channelTable);
    v->addWidget(chBox, 1);

    auto *hint = new QLabel(QString::fromUtf8("滚轮缩放 · 拖动平移 · 双击恢复实时"));
    hint->setStyleSheet(QStringLiteral("color: gray;"));
    v->addWidget(hint);

    splitter->addWidget(side);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({1000, 280});
    return splitter;
}

QWidget *MainWindow::buildLogTab()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);

    auto *bar = new QHBoxLayout;
    m_levelCombo = new QComboBox;
    m_levelCombo->addItem(QString::fromUtf8("全部级别"), 0);
    m_levelCombo->addItem(QString::fromUtf8("INFO 及以上"), 1);
    m_levelCombo->addItem(QString::fromUtf8("WARN 及以上"), 2);
    m_levelCombo->addItem(QString::fromUtf8("仅 ERROR"), 3);
    connect(m_levelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { m_logProxy->setMinLevel(m_levelCombo->currentData().toInt()); });

    m_sourceCombo = new QComboBox;
    m_sourceCombo->addItem(QString::fromUtf8("全部来源"), QString());
    m_sourceCombo->addItem(sourceDevice(), sourceDevice());
    m_sourceCombo->addItem(sourceHost(), sourceHost());
    connect(m_sourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { m_logProxy->setSourceFilter(m_sourceCombo->currentData().toString()); });

    m_keywordEdit = new QLineEdit;
    m_keywordEdit->setPlaceholderText(QString::fromUtf8("关键字过滤"));
    m_keywordEdit->setClearButtonEnabled(true);
    connect(m_keywordEdit, &QLineEdit::textChanged, m_logProxy, &LogFilterProxy::setKeyword);

    m_autoScrollCheck = new QCheckBox(QString::fromUtf8("自动滚动"));
    m_autoScrollCheck->setChecked(true);

    auto *clearBtn = new QPushButton(QString::fromUtf8("清空"));
    connect(clearBtn, &QPushButton::clicked, m_logModel, &LogModel::clear);
    auto *exportBtn = new QPushButton(QString::fromUtf8("导出当前筛选结果..."));
    connect(exportBtn, &QPushButton::clicked, this, &MainWindow::onExportLogs);

    bar->addWidget(m_levelCombo);
    bar->addWidget(m_sourceCombo);
    bar->addWidget(m_keywordEdit, 1);
    bar->addWidget(m_autoScrollCheck);
    bar->addWidget(clearBtn);
    bar->addWidget(exportBtn);
    v->addLayout(bar);

    m_logView = new QTableView;
    m_logView->setModel(m_logProxy);
    m_logView->verticalHeader()->setVisible(false);
    m_logView->verticalHeader()->setDefaultSectionSize(20);
    m_logView->horizontalHeader()->setStretchLastSection(true);
    m_logView->setColumnWidth(LogModel::ColTime, 180);
    m_logView->setColumnWidth(LogModel::ColLevel, 60);
    m_logView->setColumnWidth(LogModel::ColSource, 60);
    m_logView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_logView->setWordWrap(false);
    m_logView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    v->addWidget(m_logView, 1);
    return w;
}

QWidget *MainWindow::buildRawTab()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);

    auto *bar = new QHBoxLayout;
    m_rawEnableCheck = new QCheckBox(QString::fromUtf8("显示原始报文"));
    m_rawEnableCheck->setChecked(true);
    connect(m_rawEnableCheck, &QCheckBox::toggled, this, [this](bool on) { m_link->setRawEchoEnabled(on); });
    auto *clearBtn = new QPushButton(QString::fromUtf8("清空"));
    bar->addWidget(m_rawEnableCheck);
    bar->addStretch(1);
    bar->addWidget(clearBtn);
    v->addLayout(bar);

    m_rawView = new QPlainTextEdit;
    m_rawView->setReadOnly(true);
    m_rawView->setMaximumBlockCount(kMaxRawLines);
    m_rawView->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_rawView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    connect(clearBtn, &QPushButton::clicked, m_rawView, &QPlainTextEdit::clear);
    v->addWidget(m_rawView, 1);

    auto *sendRow = new QHBoxLayout;
    m_sendEdit = new QLineEdit;
    m_sendEdit->setPlaceholderText(QString::fromUtf8("十六进制发送，如: AA 55 10 00 00 ..（空格可省略）"));
    m_sendEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    connect(m_sendEdit, &QLineEdit::returnPressed, this, &MainWindow::onSendHex);
    auto *sendBtn = new QPushButton(QString::fromUtf8("发送"));
    connect(sendBtn, &QPushButton::clicked, this, &MainWindow::onSendHex);
    auto *hbBtn = new QPushButton(QString::fromUtf8("填入心跳帧"));
    connect(hbBtn, &QPushButton::clicked, this, [this] {
        m_sendEdit->setText(QString::fromLatin1(m_link->protocol()->encodeHeartbeat().toHex(' ').toUpper()));
    });
    sendRow->addWidget(m_sendEdit, 1);
    sendRow->addWidget(hbBtn);
    sendRow->addWidget(sendBtn);
    v->addLayout(sendRow);
    return w;
}

void MainWindow::buildStatusBar()
{
    m_statusConn = new QLabel(QString::fromUtf8("未连接"));
    m_statusRx = new QLabel;
    m_statusRate = new QLabel;
    m_statusErr = new QLabel;
    m_statusRec = new QLabel;
    statusBar()->addWidget(m_statusConn, 1);
    statusBar()->addPermanentWidget(m_statusRec);
    statusBar()->addPermanentWidget(m_statusRate);
    statusBar()->addPermanentWidget(m_statusRx);
    statusBar()->addPermanentWidget(m_statusErr);
}

// ============================ 连接 ============================

void MainWindow::onModeChanged(int)
{
    const bool udp = m_modeCombo->currentData().toInt() == DeviceLink::Udp;
    m_localPortLabel->setVisible(udp);
    m_localPortSpin->setVisible(udp);
}

void MainWindow::setInputsEnabled(bool enabled)
{
    m_modeCombo->setEnabled(enabled);
    m_hostEdit->setEnabled(enabled);
    m_portSpin->setEnabled(enabled);
    m_localPortSpin->setEnabled(enabled);
}

void MainWindow::onConnectClicked()
{
    DeviceLink *link = m_link;
    if (m_linkOpen) {
        QMetaObject::invokeMethod(link, [link] { link->closeLink(); }, Qt::QueuedConnection);
        m_linkOpen = false;
        m_connectBtn->setText(QString::fromUtf8("连接"));
        setInputsEnabled(true);
        return;
    }

    const QString host = m_hostEdit->text().trimmed();
    if (host.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), QString::fromUtf8("请填写设备地址"));
        return;
    }
    const int mode = m_modeCombo->currentData().toInt();
    const quint16 port = quint16(m_portSpin->value());
    const quint16 localPort = quint16(m_localPortSpin->value());
    QMetaObject::invokeMethod(link, [link, mode, host, port, localPort] {
        link->openLink(mode, host, port, localPort);
    }, Qt::QueuedConnection);
    ++m_openAttempt;   // 队列调用保持顺序，第 N 次投递对应 DeviceLink 的第 N 次 openLink
    m_linkOpen = true;
    m_connectBtn->setText(QString::fromUtf8("断开"));
    setInputsEnabled(false);
    saveSettings();
}

void MainWindow::onConnectionChanged(bool connected, const QString &desc)
{
    m_connected = connected;
    m_connDesc = desc;
    if (!connected)
        m_dataStalled = false;
    refreshConnStatus();
}

void MainWindow::onDataStall(bool stalled)
{
    m_dataStalled = stalled;
    refreshConnStatus();
}

void MainWindow::refreshConnStatus()
{
    if (m_connected && m_dataStalled) {
        m_statusConn->setText(m_connDesc + QString::fromUtf8("（无数据）"));
        m_statusConn->setStyleSheet(QStringLiteral("color: #e67e22;"));   // 橙色：已连接但设备不发数据
        return;
    }
    m_statusConn->setText(m_connDesc);
    m_statusConn->setStyleSheet(m_connected ? QStringLiteral("color: #2a9d3a;") : QString());
}

void MainWindow::onLinkClosed(quint64 attempt, const QString &reason)
{
    // 只处理当前这次打开的失败通知：用户快速断开再连接时，上一次的失败不能把新连接的按钮恢复
    if (!m_linkOpen || attempt != m_openAttempt)
        return;
    m_linkOpen = false;
    m_connectBtn->setText(QString::fromUtf8("连接"));
    setInputsEnabled(true);
    m_statusConn->setText(QString::fromUtf8("未连接（%1）").arg(reason));
    m_statusConn->setStyleSheet(QStringLiteral("color: #c0392b;"));
}

// ============================ 数据 ============================

void MainWindow::onDataFrame(const DataFrame &f)
{
    m_store->append(f);
    m_recorder->writeData(f);
    ++m_framesInWindow;
}

void MainWindow::onLogEntry(const LogEntry &e)
{
    m_pendingLogs << e;
    m_recorder->writeLog(e);
}

void MainWindow::onFrameError(const QString &msg)
{
    ++m_errCount;
    if (m_errLoggedThisSec < kMaxErrLogPerSec) {   // 错误风暴时限流
        ++m_errLoggedThisSec;
        addLocalLog(LogLevel::Warn, QString::fromUtf8("协议: ") + msg);
    }
}

void MainWindow::onRawData(const QByteArray &data, bool incoming)
{
    if (!m_rawEnableCheck->isChecked())
        return;
    QString line = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    line += incoming ? QStringLiteral("  RX ") : QStringLiteral("  TX ");
    line += QStringLiteral("[%1]  ").arg(data.size(), 4);
    line += QString::fromLatin1(data.left(kMaxRawBytesPerLine).toHex(' ').toUpper());
    if (data.size() > kMaxRawBytesPerLine)
        line += QStringLiteral(" ...");
    m_pendingRaw << line;
    if (m_pendingRaw.size() > kMaxRawLines)
        m_pendingRaw.erase(m_pendingRaw.begin(), m_pendingRaw.begin() + (m_pendingRaw.size() - kMaxRawLines));
}

void MainWindow::onRxBytes(qint64 n)
{
    m_rxTotal += n;
}

void MainWindow::addLocalLog(LogLevel level, const QString &text)
{
    LogEntry e;
    e.timeMs = QDateTime::currentMSecsSinceEpoch();
    e.level = level;
    e.source = sourceHost();
    e.text = text;
    onLogEntry(e);
}

void MainWindow::onUiTick()
{
    ++m_tick;
    if (!m_plot->isPaused())
        m_plot->update();

    if (!m_pendingLogs.isEmpty()) {
        m_logModel->append(m_pendingLogs);
        m_pendingLogs.clear();
        if (m_autoScrollCheck->isChecked())
            m_logView->scrollToBottom();
    }
    if (!m_pendingRaw.isEmpty()) {
        m_rawView->appendPlainText(m_pendingRaw.join(QLatin1Char('\n')));
        m_pendingRaw.clear();
    }

    if (m_rateTimer.elapsed() >= 1000) {
        m_frameRate = m_framesInWindow * 1000.0 / m_rateTimer.restart();
        m_framesInWindow = 0;
        m_errLoggedThisSec = 0;
    }

    if (m_tick % 6 == 0) {   // ~200ms 刷新一次数值和状态栏
        m_updatingTable = true;
        for (int ch = 0; ch < m_channelTable->rowCount(); ++ch) {
            const double v = m_store->lastValue(ch);
            if (QTableWidgetItem *it = m_channelTable->item(ch, 2))
                it->setText(std::isnan(v) ? QStringLiteral("-") : QString::number(v, 'g', 6));
        }
        m_updatingTable = false;

        m_statusRx->setText(QString::fromUtf8("接收 %1").arg(humanBytes(m_rxTotal)));
        m_statusRate->setText(QString::fromUtf8("%1 帧/s").arg(m_frameRate, 0, 'f', 1));
        m_statusErr->setText(QString::fromUtf8("错误帧 %1").arg(m_errCount));
        m_statusErr->setStyleSheet(m_errCount ? QStringLiteral("color: #c0392b;") : QString());
        m_statusRec->setText(m_recorder->isRecording()
                                 ? QString::fromUtf8("● 录制中 %1").arg(humanBytes(m_recorder->bytesWritten()))
                                 : QString());
        m_statusRec->setStyleSheet(QStringLiteral("color: #c0392b;"));
    }
}

// ============================ 通道表 ============================

QString MainWindow::channelName(int ch) const
{
    const QString n = m_channelNames.value(ch);
    return n.isEmpty() ? QStringLiteral("CH%1").arg(ch) : n;
}

void MainWindow::rebuildChannelTable()
{
    const int n = m_store->channelCount();
    m_updatingTable = true;
    const int old = m_channelTable->rowCount();
    m_channelTable->setRowCount(n);
    for (int ch = old; ch < n; ++ch) {
        auto *show = new QTableWidgetItem;
        show->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        show->setCheckState(m_plot->channelVisible(ch) ? Qt::Checked : Qt::Unchecked);
        show->setData(Qt::DecorationRole, PlotWidget::channelColor(ch));
        m_channelTable->setItem(ch, 0, show);

        auto *name = new QTableWidgetItem(channelName(ch));
        name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsEditable);
        m_channelTable->setItem(ch, 1, name);

        auto *value = new QTableWidgetItem(QStringLiteral("-"));
        value->setFlags(Qt::ItemIsEnabled);
        value->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_channelTable->setItem(ch, 2, value);
    }
    m_updatingTable = false;
    while (m_channelNames.size() < n)
        m_channelNames << QString();
    m_plot->setChannelNames(m_channelNames);
}

void MainWindow::onChannelItemChanged(QTableWidgetItem *item)
{
    if (m_updatingTable || !item)
        return;
    const int ch = item->row();
    if (item->column() == 0) {
        m_plot->setChannelVisible(ch, item->checkState() == Qt::Checked);
    } else if (item->column() == 1) {
        while (m_channelNames.size() <= ch)
            m_channelNames << QString();
        m_channelNames[ch] = item->text().trimmed();
        m_plot->setChannelNames(m_channelNames);
    }
}

// ============================ 录制 / 导出 / 发送 ============================

void MainWindow::onBrowseRecordDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, QString::fromUtf8("选择录制目录"), m_recordDirEdit->text());
    if (!dir.isEmpty())
        m_recordDirEdit->setText(dir);
}

void MainWindow::onRecordToggled(bool on)
{
    if (on) {
        QString dir = m_recordDirEdit->text().trimmed();
        if (dir.isEmpty())
            dir = defaultRecordDir();
        QString err;
        if (!m_recorder->start(dir, &err)) {
            QMessageBox::warning(this, windowTitle(), QString::fromUtf8("无法开始录制: %1").arg(err));
            QSignalBlocker b(m_recordBtn);
            m_recordBtn->setChecked(false);
            return;
        }
        m_recordBtn->setText(QString::fromUtf8("停止录制"));
        m_recordDirEdit->setEnabled(false);
        m_browseBtn->setEnabled(false);
        addLocalLog(LogLevel::Info, QString::fromUtf8("开始录制: %1 , %2").arg(m_recorder->dataPath(), m_recorder->logPath()));
    } else {
        const QString data = m_recorder->dataPath();
        m_recorder->stop();
        m_recordBtn->setText(QString::fromUtf8("开始录制"));
        m_recordDirEdit->setEnabled(true);
        m_browseBtn->setEnabled(true);
        addLocalLog(LogLevel::Info, QString::fromUtf8("停止录制，文件在 %1").arg(QFileInfo(data).absolutePath()));
    }
}

void MainWindow::onExportLogs()
{
    const QString def = QDir(m_recordDirEdit->text()).filePath(
        QStringLiteral("logs_%1.csv").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    QString selectedFilter;
    const QString path = QFileDialog::getSaveFileName(this, QString::fromUtf8("导出日志"), def,
                                                      QString::fromUtf8("CSV 表格 (*.csv);;文本 (*.txt)"), &selectedFilter);
    if (path.isEmpty())
        return;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, windowTitle(), QString::fromUtf8("无法写入: %1").arg(f.errorString()));
        return;
    }
    const bool csv = path.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive);
    f.write("\xEF\xBB\xBF", 3);
    if (csv)
        f.write(QString::fromUtf8("时间,级别,来源,内容\n").toUtf8());

    const int rows = m_logProxy->rowCount();
    for (int r = 0; r < rows; ++r) {
        const int src = m_logProxy->mapToSource(m_logProxy->index(r, 0)).row();
        const LogEntry &e = m_logModel->entry(src);
        QString line = csv ? QStringLiteral("%1,%2,%3,%4").arg(formatTime(e.timeMs), levelName(e.level),
                                                               csvEscape(e.source), csvEscape(e.text))
                           : Recorder::formatLogLine(e);
        line += QLatin1Char('\n');
        f.write(line.toUtf8());
    }
    f.close();
    addLocalLog(LogLevel::Info, QString::fromUtf8("已导出 %1 条日志到 %2").arg(rows).arg(path));
}

void MainWindow::onSendHex()
{
    const QByteArray hex = m_sendEdit->text().toLatin1();
    const QByteArray data = QByteArray::fromHex(hex);
    if (data.isEmpty()) {
        addLocalLog(LogLevel::Warn, QString::fromUtf8("发送内容为空或不是十六进制"));
        return;
    }
    DeviceLink *link = m_link;
    QMetaObject::invokeMethod(link, [link, data] { link->send(data); }, Qt::QueuedConnection);
}

// ============================ 设置 ============================

void MainWindow::loadSettings()
{
    QSettings s;
    const int mode = s.value(QStringLiteral("link/mode"), 0).toInt();
    const int idx = m_modeCombo->findData(mode);
    if (idx >= 0)
        m_modeCombo->setCurrentIndex(idx);
    m_hostEdit->setText(s.value(QStringLiteral("link/host"), m_hostEdit->text()).toString());
    m_portSpin->setValue(s.value(QStringLiteral("link/port"), m_portSpin->value()).toInt());
    m_localPortSpin->setValue(s.value(QStringLiteral("link/localPort"), m_localPortSpin->value()).toInt());
    m_recordDirEdit->setText(s.value(QStringLiteral("record/dir"), m_recordDirEdit->text()).toString());
    m_plot->setWindowSeconds(s.value(QStringLiteral("plot/window"), m_plot->windowSeconds()).toDouble());
    m_windowSpin->setValue(m_plot->windowSeconds());
    m_channelNames = s.value(QStringLiteral("plot/channelNames")).toStringList();
    m_plot->setChannelNames(m_channelNames);
    restoreGeometry(s.value(QStringLiteral("ui/geometry")).toByteArray());
}

void MainWindow::saveSettings()
{
    QSettings s;
    s.setValue(QStringLiteral("link/mode"), m_modeCombo->currentData().toInt());
    s.setValue(QStringLiteral("link/host"), m_hostEdit->text().trimmed());
    s.setValue(QStringLiteral("link/port"), m_portSpin->value());
    s.setValue(QStringLiteral("link/localPort"), m_localPortSpin->value());
    s.setValue(QStringLiteral("record/dir"), m_recordDirEdit->text().trimmed());
    s.setValue(QStringLiteral("plot/window"), m_plot->windowSeconds());
    s.setValue(QStringLiteral("plot/channelNames"), m_channelNames);
    s.setValue(QStringLiteral("ui/geometry"), saveGeometry());
}
