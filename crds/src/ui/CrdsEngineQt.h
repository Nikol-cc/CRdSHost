// 把纯 C++ 引擎接到 Qt：引擎回调在处理线程里只往缓冲里放，界面线程定时（30fps）取出再发信号。
// 所有信号都在界面线程发出，接收方不用考虑线程安全。
#pragma once

#include "acq/DigitizerFactory.h"
#include "acq/SimDigitizer.h"
#include "engine/CrdsEngine.h"

#include <QObject>
#include <QPair>
#include <QString>
#include <QTimer>
#include <QVector>

#include <memory>
#include <mutex>
#include <vector>

class CrdsEngineQt : public QObject {
    Q_OBJECT
public:
    explicit CrdsEngineQt(QObject *parent = nullptr);
    ~CrdsEngineQt() override;

    crds::CrdsEngine &engine() { return m_engine; }
    // 当前是仿真卡时返回它，接 NI 卡时为 nullptr
    crds::SimDigitizer *simDigitizer() const { return m_sim; }

    // 更换采集卡（只能在停止状态调用）。选择与当前相同则什么都不做。
    // 失败时保留原采集卡，err 写明原因
    bool setDigitizer(const crds::DigitizerChoice &choice, QString *err);
    const crds::DigitizerChoice &digitizerChoice() const { return m_choice; }
    // 枚举 NI-DAQmx 设备（驱动库路径取自 choice）；失败时返回空并写 err
    std::vector<crds::DaqmxDigitizer::DeviceInfo> listDaqmxDevices(const crds::DigitizerChoice &choice, QString *err);

    bool start(const crds::AcqConfig &cfg, QString *err);
    void stop();
    bool running() const { return m_engine.running(); }

signals:
    void frameReady(std::shared_ptr<const crds::DisplayFrame> frame);
    void rowsReady(const QVector<crds::FitRow> &rows);
    void groupReady(const crds::GroupRow &group);
    void spectrumReady(const QVector<crds::GroupRow> &points, double conc, double concKalman);
    void faultRaised(int code, const QString &message);
    void logMessage(int level, const QString &message);
    void statsUpdated(const crds::EngineStats &stats);

private:
    void drain();

    crds::CrdsEngine m_engine;
    crds::DigitizerFactory m_factory;
    crds::DigitizerChoice m_choice;
    crds::SimDigitizer *m_sim = nullptr;
    QTimer m_timer;
    int m_statsTick = 0;
    bool m_draining = false;  // drain 发信号期间接收方又调 stop() 时不嵌套取数，避免打乱先后顺序

    std::mutex m_mutex;  // 保护下面这些缓冲
    std::shared_ptr<const crds::DisplayFrame> m_frame;
    QVector<crds::FitRow> m_rows;
    QVector<crds::GroupRow> m_groups;
    struct Spectrum {
        QVector<crds::GroupRow> points;
        double conc = 0.0, concK = 0.0;
    };
    QVector<Spectrum> m_spectra;
    // 故障连同它放进缓冲时已有的拟合结果条数：drain 时按产生顺序与拟合结果交错发送（crds::emitInOrder）
    struct PendingFault {
        int code = 0;
        QString message;
        int rowsBefore = 0;
    };
    QVector<PendingFault> m_faults;
    QVector<QPair<int, QString>> m_logs;
};
