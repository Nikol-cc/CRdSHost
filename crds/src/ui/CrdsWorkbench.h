// CRDS 工作台：工具栏 + 虚拟示波器 / 分析看板 / 离线分析 / 参数 / 日志 五个标签页
// 可单独运行（workbench_main.cpp），也可以作为一个标签页嵌进现有 MainWindow。
#pragma once

#include <QHash>
#include <QWidget>

class AnalysisPage;
class BatchPage;
class CrdsEngineQt;
class ParamPage;
class QAction;
class QLabel;
class QPlainTextEdit;
class QTabWidget;
class ScopePage;

namespace crds {
struct EngineStats;
struct SimParams;
}

class CrdsWorkbench : public QWidget {
    Q_OBJECT
public:
    explicit CrdsWorkbench(QWidget *parent = nullptr);
    ~CrdsWorkbench() override;

signals:
    // 转给 MainWindow 的日志表：level 0 DEBUG / 1 INFO / 2 WARN / 3 ERROR
    void logMessage(int level, const QString &text);

private:
    void applyParams();
    bool ensureDigitizer();  // 参数页选的采集卡与当前不同时重建；失败弹窗并保留原采集卡
    void showDevices();      // “查找设备”：列出 NI-DAQmx 设备
    bool runSelfTest(bool quietIfOk);
    void startAcq();
    void stopAcq();
    void toggleRecording(bool on);
    void calibrate();
    void abortCalibration();  // 停止、掉线时中止标定并恢复仿真参数
    crds::SimParams currentSimParams() const;  // 参数页的仿真参数；标定期间叠加空腔覆盖
    void onFault(int code, const QString &msg);
    void onStats(const crds::EngineStats &s);
    void appendLog(int level, const QString &text);
    void updateButtons();

    CrdsEngineQt *m_engine;
    ScopePage *m_scope;
    AnalysisPage *m_analysis;
    BatchPage *m_batch;  // 离线批量分析（S2.7b）
    ParamPage *m_params;
    QPlainTextEdit *m_log;
    QTabWidget *m_tabs;
    QLabel *m_status;
    QAction *m_aSelfTest;
    QAction *m_aStart;
    QAction *m_aStop;
    QAction *m_aCalib;
    QAction *m_aRecord;
    QHash<int, qint64> m_lastPopupMs;  // 同类告警 5 秒内只弹一次
    bool m_calibrating = false;
    // 仿真卡上空腔标定得到的 τ0（µs）：只在本次运行的仿真卡上使用，不写入参数页；换卡时清零
    double m_simTau0us = 0.0;
    double m_loggedSimTau0us = 0.0;  // 上次写日志的仿真 τ0，避免每次应用参数都刷日志
};
