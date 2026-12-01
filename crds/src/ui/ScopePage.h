// 虚拟示波器（规格书 3.3）：原始衰荡波形、TTL 触发波形、降噪平均波形、拟合对比曲线
#pragma once

#include "engine/Results.h"

#include <QWidget>

#include <memory>

class FramePlotWidget;
class QLabel;

class ScopePage : public QWidget {
    Q_OBJECT
public:
    explicit ScopePage(QWidget *parent = nullptr);
    void showFrame(const std::shared_ptr<const crds::DisplayFrame> &f);
    void setTrueTau(double tau_us);  // 仿真真值，便于对照
    QList<FramePlotWidget *> plots() const;

private:
    FramePlotWidget *m_raw;
    FramePlotWidget *m_ttl;
    FramePlotWidget *m_avg;
    FramePlotWidget *m_fit;
    int m_sRaw, m_sTtl, m_sAvg, m_sWinStart, m_sFitData, m_sFitModel;
    QLabel *m_amp;
    QLabel *m_snr;
    QLabel *m_tau;
    QLabel *m_r2;
    QLabel *m_truth;
};
