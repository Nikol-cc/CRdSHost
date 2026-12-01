#include "AnalysisPage.h"

#include "FramePlotWidget.h"

#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QToolBar>

#include <cmath>

namespace {

QString u(const char *s)
{
    return QString::fromUtf8(s);
}

// 吸收系数等很小的量用科学计数法
QString sciText(double v, const QString &unit)
{
    return QStringLiteral("%1 %2").arg(QString::number(v, 'e', 4), unit);
}

} // namespace

AnalysisPage::AnalysisPage(QWidget *parent) : QMainWindow(parent)
{
    setWindowFlags(Qt::Widget);  // 作为普通控件嵌在标签页里
    setDockNestingEnabled(true);

    m_raw = new FramePlotWidget(u("原始光电波形"));
    m_raw->setAxisLabels(u("时间 (µs)"), QStringLiteral("mV"));
    m_sRaw = m_raw->addSeries(QString(), QColor(31, 119, 180));

    m_fit = new FramePlotWidget(u("降噪曲线 + 拟合对比"));
    m_fit->setAxisLabels(u("拟合区间内时间 (µs)"), QStringLiteral("mV"));
    m_sFitData = m_fit->addSeries(u("降噪数据"), QColor(44, 160, 44));
    m_sFitModel = m_fit->addSeries(u("指数拟合"), QColor(214, 39, 40), Qt::DashLine);

    m_resid = new FramePlotWidget(u("拟合残差"));
    m_resid->setAxisLabels(u("拟合区间内时间 (µs)"), QStringLiteral("mV"));
    m_sResid = m_resid->addSeries(QString(), QColor(148, 103, 189));

    m_tau = new FramePlotWidget(u("衰荡时间时序"));
    m_tau->setAxisLabels(u("时间 (s)"), u("τ (µs)"));
    m_sTau = m_tau->addSeries(u("有效"), QColor(31, 119, 180));
    m_sTauBad = m_tau->addSeries(u("R² 不达标"), QColor(214, 39, 40), Qt::SolidLine, true);

    m_conc = new FramePlotWidget(u("气体浓度时序"));
    m_conc->setAxisLabels(u("时间 (s)"), QStringLiteral("ppm"));
    m_sConc = m_conc->addSeries(u("单次"), QColor(160, 160, 160));
    m_sConcK = m_conc->addSeries(u("卡尔曼平滑"), QColor(214, 39, 40));

    m_spec = new FramePlotWidget(u("吸收谱（扫描模式）"));
    m_spec->setAxisLabels(u("波数 (cm⁻¹)"), u("α (cm⁻¹)"));
    m_sSpec = m_spec->addSeries(u("测量"), QColor(31, 119, 180), Qt::SolidLine, true);
    m_sSpecFit = m_spec->addSeries(u("连线"), QColor(31, 119, 180), Qt::DotLine);

    // 光学参数面板
    auto *panel = new QWidget;
    auto *form = new QFormLayout(panel);
    const QList<QPair<QString, QString>> items = {
        {QStringLiteral("tau"), u("衰荡时间 τ")},       {QStringLiteral("tauErr"), u("τ 标准误")},
        {QStringLiteral("r2"), u("决定系数 R²")},       {QStringLiteral("snr"), u("信噪比 SNR")},
        {QStringLiteral("amp"), u("幅值 A")},           {QStringLiteral("tau0"), u("空腔 τ0")},
        {QStringLiteral("refl"), u("腔镜反射率 R")},     {QStringLiteral("alpha"), u("吸收系数 α")},
        {QStringLiteral("loss"), u("单程附加损耗")},     {QStringLiteral("conc"), u("浓度")},
        {QStringLiteral("concK"), u("浓度（卡尔曼）")},  {QStringLiteral("nu"), u("当前波数")},
        {QStringLiteral("counts"), u("有效 / 拒绝")},    {QStringLiteral("rate"), u("拟合速率")},
        {QStringLiteral("queue"), u("队列 / 丢弃")},
    };
    for (const auto &it : items) {
        auto *l = new QLabel(QStringLiteral("—"));
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        QFont f = l->font();
        f.setFamily(QStringLiteral("Consolas"));
        f.setStyleHint(QFont::Monospace);
        l->setFont(f);
        m_values.insert(it.first, l);
        form->addRow(it.second, l);
    }

    setCentralWidget(m_fit);
    auto dock = [this](const QString &name, const QString &title, QWidget *w, Qt::DockWidgetArea area) {
        auto *d = new QDockWidget(title, this);
        d->setObjectName(name);  // saveState 需要
        d->setWidget(w);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                       QDockWidget::DockWidgetClosable);
        addDockWidget(area, d);
        return d;
    };
    QDockWidget *dRaw = dock(QStringLiteral("dockRaw"), u("原始光电波形"), m_raw, Qt::LeftDockWidgetArea);
    QDockWidget *dRes = dock(QStringLiteral("dockResid"), u("残差"), m_resid, Qt::LeftDockWidgetArea);
    QDockWidget *dPar = dock(QStringLiteral("dockParams"), u("光学参数"), panel, Qt::RightDockWidgetArea);
    QDockWidget *dTau = dock(QStringLiteral("dockTau"), u("衰荡时间时序"), m_tau, Qt::BottomDockWidgetArea);
    QDockWidget *dCon = dock(QStringLiteral("dockConc"), u("浓度时序"), m_conc, Qt::BottomDockWidgetArea);
    QDockWidget *dSpe = dock(QStringLiteral("dockSpec"), u("吸收谱"), m_spec, Qt::RightDockWidgetArea);
    splitDockWidget(dRaw, dRes, Qt::Vertical);
    splitDockWidget(dTau, dCon, Qt::Horizontal);
    splitDockWidget(dPar, dSpe, Qt::Vertical);

    auto *tb = addToolBar(u("看板"));
    tb->setObjectName(QStringLiteral("analysisToolbar"));
    tb->setMovable(false);
    tb->addAction(u("导出全部 PNG…"), this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, u("选择导出目录"));
        if (dir.isEmpty())
            return;
        QString err;
        if (exportAll(dir, &err))
            QMessageBox::information(this, u("导出完成"), u("已导出到 %1").arg(QDir::toNativeSeparators(dir)));
        else
            QMessageBox::warning(this, u("导出失败"), err);
    });
    tb->addAction(u("清空时序"), this, &AnalysisPage::clearSeries);
    tb->addAction(u("恢复默认布局"), this, &AnalysisPage::restoreDefaultLayout);
    QMenu *views = createPopupMenu();  // 勾选显示哪些停靠窗口
    if (views) {
        views->setTitle(u("显示窗口"));
        tb->addAction(views->menuAction());
    }

    m_defaultState = saveState();
    QSettings s;
    const QByteArray st = s.value(QStringLiteral("crds/analysisLayout")).toByteArray();
    if (!st.isEmpty())
        restoreState(st);
}

AnalysisPage::~AnalysisPage()
{
    QSettings s;
    s.setValue(QStringLiteral("crds/analysisLayout"), saveState());
}

void AnalysisPage::restoreDefaultLayout()
{
    restoreState(m_defaultState);
    const auto docks = findChildren<QDockWidget *>();
    for (QDockWidget *d : docks)
        d->show();
}

void AnalysisPage::setValue(const QString &key, const QString &text)
{
    if (QLabel *l = m_values.value(key))
        l->setText(text);
}

void AnalysisPage::showFrame(const std::shared_ptr<const crds::DisplayFrame> &f)
{
    if (!f)
        return;
    const double dtUs = f->dt * 1e6;
    m_raw->setWaveform(m_sRaw, f->raw.data(), static_cast<int>(f->raw.size()), -f->preTrigger * dtUs, dtUs, 1e3);
    if (f->hasFit) {
        const int n = f->window.end - f->window.start;
        m_fit->setWaveform(m_sFitData, f->averaged.data() + f->window.start, n, 0.0, dtUs, 1e3);
        m_fit->setWaveform(m_sFitModel, f->fit.model.data(), static_cast<int>(f->fit.model.size()), 0.0, dtUs, 1e3);
        m_resid->setWaveform(m_sResid, f->fit.residual.data(), static_cast<int>(f->fit.residual.size()), 0.0, dtUs,
                             1e3);
    }
    const crds::FitRow &r = f->row;
    if (f->hasFit) {
        setValue(QStringLiteral("tau"), u("%1 µs").arg(r.tau_us, 0, 'f', 4));
        setValue(QStringLiteral("tauErr"), u("%1 µs").arg(r.tauStdErr_us, 0, 'f', 4));
        setValue(QStringLiteral("r2"), QString::number(r.r2, 'f', 6) + (r.valid ? QString() : u("（不达标）")));
        setValue(QStringLiteral("snr"), QString::number(r.snr, 'f', 1));
        setValue(QStringLiteral("amp"), QStringLiteral("%1 mV").arg(r.A_mV, 0, 'f', 2));
        if (r.reflectivity > 0) {
            setValue(QStringLiteral("refl"), QString::number(r.reflectivity, 'f', 7));
            setValue(QStringLiteral("alpha"), sciText(r.alpha_cm, u("cm⁻¹")));
            setValue(QStringLiteral("loss"), sciText(r.loss, QString()));
            if (r.scanIndex < 0) {
                setValue(QStringLiteral("conc"), QStringLiteral("%1 ppm").arg(r.conc_ppm, 0, 'f', 2));
                setValue(QStringLiteral("concK"), QStringLiteral("%1 ppm").arg(r.concKalman_ppm, 0, 'f', 2));
            }
        } else {
            setValue(QStringLiteral("refl"), u("未标定 τ0"));
            setValue(QStringLiteral("alpha"), u("未标定 τ0"));
        }
    }
    setValue(QStringLiteral("nu"), u("%1 cm⁻¹").arg(r.wavenumber, 0, 'f', 4));
}

void AnalysisPage::addRows(const QVector<crds::FitRow> &rows)
{
    if (rows.isEmpty())
        return;
    if (m_t0Ms == 0)
        m_t0Ms = rows.front().hostTimeMs;
    for (const crds::FitRow &r : rows) {
        const double t = (r.hostTimeMs - m_t0Ms) / 1000.0;
        m_tau->appendPoint(r.valid ? m_sTau : m_sTauBad, t, r.tau_us);
        if (r.valid && r.reflectivity > 0 && r.scanIndex < 0) {
            m_conc->appendPoint(m_sConc, t, r.conc_ppm);
            m_conc->appendPoint(m_sConcK, t, r.concKalman_ppm);
        }
    }
}

void AnalysisPage::showSpectrum(const QVector<crds::GroupRow> &pts, double conc, double concKalman)
{
    QVector<double> x, y;
    for (const crds::GroupRow &g : pts) {
        x.push_back(g.wavenumber);
        y.push_back(g.alphaMean_cm);
    }
    m_spec->setData(m_sSpec, x, y);
    m_spec->setData(m_sSpecFit, x, y);
    if (conc > 0) {
        setValue(QStringLiteral("conc"), u("%1 ppm（扫描）").arg(conc, 0, 'f', 2));
        setValue(QStringLiteral("concK"), QStringLiteral("%1 ppm").arg(concKalman, 0, 'f', 2));
        if (!pts.isEmpty()) {
            if (m_t0Ms == 0)
                m_t0Ms = pts.back().hostTimeMs;
            const double ts = (pts.back().hostTimeMs - m_t0Ms) / 1000.0;
            m_conc->appendPoint(m_sConc, ts, conc);
            m_conc->appendPoint(m_sConcK, ts, concKalman);
        }
    }
}

void AnalysisPage::showStats(const crds::EngineStats &s)
{
    setValue(QStringLiteral("tau0"), s.tau0_us > 0 ? u("%1 µs").arg(s.tau0_us, 0, 'f', 4) : u("未标定"));
    setValue(QStringLiteral("counts"), QStringLiteral("%1 / %2").arg(s.valid).arg(s.rejected));
    setValue(QStringLiteral("rate"), u("%1 次/秒").arg(s.fitsPerSecond, 0, 'f', 1));
    setValue(QStringLiteral("queue"), QStringLiteral("%1 / %2").arg(s.queueDepth).arg(s.dropped));
}

void AnalysisPage::clearSeries()
{
    m_tau->clearData();
    m_conc->clearData();
    m_spec->clearData();
    m_t0Ms = 0;
}

bool AnalysisPage::exportAll(const QString &dir, QString *err)
{
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QList<FramePlotWidget *> plots = {m_raw, m_fit, m_resid, m_tau, m_conc, m_spec};
    for (FramePlotWidget *p : plots) {
        const QString path = QDir(dir).filePath(QStringLiteral("%1_%2.png").arg(p->title(), stamp));
        if (!p->exportPng(path)) {
            if (err)
                *err = u("无法写入 %1").arg(QDir::toNativeSeparators(path));
            return false;
        }
    }
    // 光学参数面板也存一张
    if (QWidget *panel = m_values.isEmpty() ? nullptr : m_values.first()->parentWidget()) {
        panel->grab().save(QDir(dir).filePath(u("光学参数_%1.png").arg(stamp)), "PNG");
    }
    return true;
}
