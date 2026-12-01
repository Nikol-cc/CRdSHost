#pragma once

#include <QElapsedTimer>
#include <QMainWindow>
#include <QStringList>
#include <QVector>

#include "core/Types.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableView;
class QTableWidget;
class QTableWidgetItem;
class QThread;
class QTimer;

class DataStore;
class DeviceLink;
class LogFilterProxy;
class LogModel;
class PlotWidget;
class Recorder;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onConnectClicked();
    void onModeChanged(int index);
    void onConnectionChanged(bool connected, const QString &desc);
    void onLinkClosed(quint64 attempt, const QString &reason);
    void onDataStall(bool stalled);
    void onDataFrame(const DataFrame &f);
    void onLogEntry(const LogEntry &e);
    void onFrameError(const QString &msg);
    void onRawData(const QByteArray &data, bool incoming);
    void onRxBytes(qint64 n);
    void onUiTick();
    void onRecordToggled(bool on);
    void onBrowseRecordDir();
    void onExportLogs();
    void onSendHex();
    void rebuildChannelTable();
    void onChannelItemChanged(QTableWidgetItem *item);

private:
    QWidget *buildConnectionBar();
    QWidget *buildPlotTab();
    QWidget *buildLogTab();
    QWidget *buildRawTab();
    void buildStatusBar();
    void setInputsEnabled(bool enabled);
    void updateConnStatus();
    void addLocalLog(LogLevel level, const QString &text);
    QString channelName(int ch) const;
    void loadSettings();
    void saveSettings();

    // 通信（工作线程）
    QThread *m_linkThread = nullptr;
    DeviceLink *m_link = nullptr;
    bool m_linkOpen = false;
    bool m_connected = false;
    bool m_dataStalled = false;  // 设备无响应（DeviceLink::dataStall）
    QString m_connDesc;          // 最近一次 connectionChanged 的描述
    quint64 m_openAttempt = 0;   // 已投递的 openLink 次数，与 DeviceLink 的编号一一对应

    // 数据
    DataStore *m_store = nullptr;
    Recorder *m_recorder = nullptr;
    LogModel *m_logModel = nullptr;
    LogFilterProxy *m_logProxy = nullptr;

    // 连接栏
    QComboBox *m_modeCombo = nullptr;
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QSpinBox *m_localPortSpin = nullptr;
    QLabel *m_localPortLabel = nullptr;
    QPushButton *m_connectBtn = nullptr;
    QPushButton *m_recordBtn = nullptr;
    QLineEdit *m_recordDirEdit = nullptr;
    QPushButton *m_browseBtn = nullptr;

    // 曲线页
    PlotWidget *m_plot = nullptr;
    QTableWidget *m_channelTable = nullptr;
    QDoubleSpinBox *m_windowSpin = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QCheckBox *m_autoYCheck = nullptr;
    QDoubleSpinBox *m_yMinSpin = nullptr;
    QDoubleSpinBox *m_yMaxSpin = nullptr;

    // 日志页
    QTableView *m_logView = nullptr;
    QComboBox *m_levelCombo = nullptr;
    QComboBox *m_sourceCombo = nullptr;
    QLineEdit *m_keywordEdit = nullptr;
    QCheckBox *m_autoScrollCheck = nullptr;

    // 报文页
    QPlainTextEdit *m_rawView = nullptr;
    QCheckBox *m_rawEnableCheck = nullptr;
    QLineEdit *m_sendEdit = nullptr;

    // 状态栏
    QLabel *m_statusConn = nullptr;
    QLabel *m_statusRx = nullptr;
    QLabel *m_statusRate = nullptr;
    QLabel *m_statusErr = nullptr;
    QLabel *m_statusRec = nullptr;

    // 批量刷新缓冲（高频数据不逐条刷界面）
    QTimer *m_uiTimer = nullptr;
    QVector<LogEntry> m_pendingLogs;
    QStringList m_pendingRaw;
    QStringList m_channelNames;
    bool m_updatingTable = false;
    int m_tick = 0;

    // 统计
    qint64 m_rxTotal = 0;
    int m_framesInWindow = 0;
    double m_frameRate = 0;
    int m_errCount = 0;
    int m_errLoggedThisSec = 0;
    QElapsedTimer m_rateTimer;
};
