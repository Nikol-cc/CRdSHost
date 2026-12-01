#include "ScopePage.h"

#include "FramePlotWidget.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QLabel *bigLabel()
{
    auto *l = new QLabel(QStringLiteral("—"));
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * 1.25);
    f.setBold(true);
    l->setFont(f);
    l->setMinimumWidth(150);
    return l;
}

} // namespace

ScopePage::ScopePage(QWidget *parent) : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);

    auto *bar = new QHBoxLayout;
    m_amp = bigLabel();
    m_snr = bigLabel();
    m_tau = bigLabel();
    m_r2 = bigLabel();
    m_truth = new QLabel;
    m_truth->setStyleSheet(QStringLiteral("color:#777;"));
    bar->addWidget(new QLabel(QString::fromUtf8("信号幅值")));
    bar->addWidget(m_amp);
    bar->addWidget(new QLabel(QString::fromUtf8("SNR")));
    bar->addWidget(m_snr);
    bar->addWidget(new QLabel(QString::fromUtf8("τ")));
    bar->addWidget(m_tau);
    bar->addWidget(new QLabel(QString::fromUtf8("R²")));
    bar->addWidget(m_r2);
    bar->addStretch();
    bar->addWidget(m_truth);
    v->addLayout(bar);

    auto *grid = new QGridLayout;
    m_raw = new FramePlotWidget(QString::fromUtf8("原始衰荡波形"));
    m_ttl = new FramePlotWidget(QString::fromUtf8("TTL 触发波形"));
    m_avg = new FramePlotWidget(QString::fromUtf8("降噪平均波形"));
    m_fit = new FramePlotWidget(QString::fromUtf8("拟合对比曲线"));
    m_raw->setAxisLabels(QString::fromUtf8("时间 (µs)"), QStringLiteral("mV"));
    m_ttl->setAxisLabels(QString::fromUtf8("时间 (µs)"), QStringLiteral("V"));
    m_avg->setAxisLabels(QString::fromUtf8("时间 (µs)"), QStringLiteral("mV"));
    m_fit->setAxisLabels(QString::fromUtf8("拟合区间内时间 (µs)"), QStringLiteral("mV"));
    m_sRaw = m_raw->addSeries(QString(), QColor(31, 119, 180));
    m_sTtl = m_ttl->addSeries(QString(), QColor(214, 39, 40));
    m_sAvg = m_avg->addSeries(QString::fromUtf8("平均"), QColor(44, 160, 44));
    m_sWinStart = m_avg->addSeries(QString::fromUtf8("拟合起点"), QColor(255, 127, 14), Qt::DashLine);
    m_sFitData = m_fit->addSeries(QString::fromUtf8("数据"), QColor(120, 120, 120), Qt::SolidLine, false);
    m_sFitModel = m_fit->addSeries(QString::fromUtf8("拟合"), QColor(214, 39, 40), Qt::DashLine);
    grid->addWidget(m_raw, 0, 0);
    grid->addWidget(m_ttl, 0, 1);
    grid->addWidget(m_avg, 1, 0);
    grid->addWidget(m_fit, 1, 1);
    v->addLayout(grid, 1);
}

QList<FramePlotWidget *> ScopePage::plots() const
{
    return {m_raw, m_ttl, m_avg, m_fit};
}

void ScopePage::setTrueTau(double tau_us)
{
    m_truth->setText(tau_us > 0 ? QString::fromUtf8("仿真真值 τ = %1 µs").arg(tau_us, 0, 'f', 3) : QString());
}

void ScopePage::showFrame(const std::shared_ptr<const crds::DisplayFrame> &f)
{
    if (!f)
        return;
    const double dtUs = f->dt * 1e6;
    const double x0 = -f->preTrigger * dtUs;
    m_raw->setWaveform(m_sRaw, f->raw.data(), static_cast<int>(f->raw.size()), x0, dtUs, 1e3);
    m_ttl->setWaveform(m_sTtl, f->rawTtl.data(), static_cast<int>(f->rawTtl.size()), x0, dtUs, 1.0);
    m_avg->setWaveform(m_sAvg, f->averaged.data(), static_cast<int>(f->averaged.size()), x0, dtUs, 1e3);

    const double amp_mV = (f->window.plateau - f->window.baseline) * 1e3;
    m_amp->setText(QStringLiteral("%1 mV").arg(amp_mV, 0, 'f', 1));

    if (f->window.ok && !f->averaged.empty()) {
        // 在平均波形上画一条竖线标出拟合起点
        const double xs = x0 + f->window.start * dtUs;
        double lo = f->averaged.front(), hi = lo;
        for (float v : f->averaged) {
            lo = std::min<double>(lo, v);
            hi = std::max<double>(hi, v);
        }
        m_avg->setData(m_sWinStart, {xs, xs}, {lo * 1e3, hi * 1e3});
    } else {
        m_avg->setData(m_sWinStart, {}, {});
    }

    if (f->hasFit) {
        const int n = f->window.end - f->window.start;
        m_fit->setWaveform(m_sFitData, f->averaged.data() + f->window.start, n, 0.0, dtUs, 1e3);
        m_fit->setWaveform(m_sFitModel, f->fit.model.data(), static_cast<int>(f->fit.model.size()), 0.0, dtUs, 1e3);
        m_snr->setText(QString::number(f->fit.snr, 'f', 0));
        m_tau->setText(QString::fromUtf8("%1 µs").arg(f->fit.tau * 1e6, 0, 'f', 3));
        m_r2->setText(QString::number(f->fit.r2, 'f', 6));
        m_r2->setStyleSheet(f->row.valid ? QString() : QStringLiteral("color:#c00;"));
    } else {
        m_fit->setWaveform(m_sFitData, nullptr, 0, 0, 1);
        m_fit->setWaveform(m_sFitModel, nullptr, 0, 0, 1);
        m_snr->setText(QStringLiteral("—"));
        m_tau->setText(f->window.why.empty() ? QStringLiteral("—") : QString::fromStdString(f->window.why));
        m_r2->setText(QStringLiteral("—"));
    }
}
