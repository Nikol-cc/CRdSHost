// 把纯 C++ 引擎接到 Qt：引擎回调在处理线程里只往缓冲里放，界面线程定时（30fps）取出再发信号。
// 所有信号都在界面线程发出，接收方不用考虑线程安全。
#pragma once

#include "acq/SimDigitizer.h"
#include "engine/CrdsEngine.h"

#include <QObject>
#include <QPair>
#include <QString>
#include <QTimer>
#include <QVector>

#include <memory>
#include <mutex>

class CrdsEngineQt : public QObject {
    Q_OBJECT
public:
    explicit CrdsEngineQt(QObject *parent = nullptr);
    ~CrdsEngineQt() override;

    crds::CrdsEngine &engine() { return m_engine; }
    // 仿真卡；以后接 NI 卡时为 nullptr
    crds::SimDigitizer *simDigitizer() const { return m_sim; }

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
    crds::SimDigitizer *m_sim = nullptr;
    QTimer m_timer;
    int m_statsTick = 0;

    std::mutex m_mutex;  // 保护下面这些缓冲
    std::shared_ptr<const crds::DisplayFrame> m_frame;
    QVector<crds::FitRow> m_rows;
    QVector<crds::GroupRow> m_groups;
    struct Spectrum {
        QVector<crds::GroupRow> points;
        double conc = 0.0, concK = 0.0;
    };
    QVector<Spectrum> m_spectra;
    QVector<QPair<int, QString>> m_faults;
    QVector<QPair<int, QString>> m_logs;
};
