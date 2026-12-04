// CRDS 工作台：工具栏 + 虚拟示波器 / 分析看板 / 离线分析 / 参数 / 日志 五个标签页
// 可单独运行（workbench_main.cpp），也可以作为一个标签页嵌进现有 MainWindow。
#pragma once

#include "engine/AlarmFeed.h"

#include <QHash>
#include <QPointer>
#include <QVector>
#include <QWidget>

#include <array>

class AnalysisPage;
class BatchPage;
class CrdsEngineQt;
class ParamPage;
class QAction;
class QLabel;
class QMessageBox;
class QPlainTextEdit;
class QTabWidget;
class QTimer;
class ScopePage;

namespace crds {
struct EngineStats;
struct FitRow;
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
    // 空腔标定完成提示：非模态（在 drain() 的信号里执行，模态框会卡住数据送达，误报采集中断）
    void showCalibrationDone(const QString &text);
    void appendLog(int level, const QString &text);
    void updateButtons();

    // ---- 报警（S2.8b-2a，规格书 3.11-3：声光 + 弹窗）----
    void applyAlarmConfig();                         // 参数页的报警设置下发给 m_alarms；不合法时提示并保持原设置
    void onRowsForAlarm(const QVector<crds::FitRow> &rows);
    bool concAvailable() const;                      // τ0 已标定且不在空腔标定中：浓度才有意义
    void syncAlarmRunning();                         // 采集开始 / 停止（含掉线自动停止）告诉报警判定
    void alarmTick();                                // 500 ms：超时判定、闪灯、响铃
    void processAlarmEvents();                       // 取出报警 / 恢复事件：写日志、弹窗
    void showAlarmPopup(crds::alarm::Kind kind, const QString &text);
    void acknowledgeAlarms();                        // “确认报警”：消音，报警保持
    void resetAlarms();                              // “复位报警”：清除全部报警
    void updateAlarmLamp();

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
    QPointer<QMessageBox> m_calibBox;  // 空腔标定完成提示（非模态）

    crds::alarm::Feed m_alarms;      // 报警判定，只在界面线程使用
    QLabel *m_alarmLamp = nullptr;   // 报警灯：绿色无报警；红色闪烁 = 未确认；红色常亮 = 已确认
    QAction *m_aAlarmAck = nullptr;
    QAction *m_aAlarmReset = nullptr;
    QTimer *m_alarmTimer = nullptr;
    int m_alarmPhase = 0;            // 闪烁 / 响铃节拍
    // 每类报警一个非模态弹窗：同一类再次报警时更新内容，不叠很多个窗口
    std::array<QPointer<QMessageBox>, crds::alarm::kKindCount> m_alarmBoxes;
};
