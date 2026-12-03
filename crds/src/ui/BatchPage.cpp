#include "BatchPage.h"

#include "acq/AcqTypes.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <set>

namespace {

QString u(const char *s)
{
    return QString::fromUtf8(s);
}

QString qs(const std::string &s)
{
    return QString::fromStdString(s);  // 核心库的字符串都是 UTF-8
}

QString displayPath(const std::string &utf8)
{
    return QDir::toNativeSeparators(qs(utf8));
}

// 非有限值显示为空（与导出 Excel 一致）
QString num(double v, int prec, char fmt = 'f')
{
    return std::isfinite(v) ? QString::number(v, fmt, prec) : QString();
}

QString countText(uint64_t v)
{
    return QString::number(static_cast<qulonglong>(v));
}

QString timeText(int64_t ms)
{
    if (ms <= 0)
        return QString();
    return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ms)).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

// 结果表最多显示的行数；导出 Excel 包含全部
constexpr size_t kMaxShownRows = 20000;

QTableWidget *makeTable(const QStringList &headers)
{
    auto *t = new QTableWidget;
    t->setColumnCount(static_cast<int>(headers.size()));  // Qt 6 的 size() 是 qsizetype
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    t->horizontalHeader()->setStretchLastSection(true);
    return t;
}

void setCell(QTableWidget *t, int row, int col, const QString &text, const QString &tip = QString())
{
    auto *it = new QTableWidgetItem(text);
    if (!tip.isEmpty())
        it->setToolTip(tip);
    t->setItem(row, col, it);
}

QString fileStatus(const crds::batch::BatchFileResult &f)
{
    if (f.skipped)
        return u("未处理");
    if (!f.ok)
        return u("失败");
    return f.truncated ? u("完成（文件截断）") : u("完成");
}

} // namespace

BatchPage::BatchPage(QWidget *parent) : QWidget(parent), m_runner(std::make_unique<crds::batch::BatchRunner>())
{
    // ---- 文件 ----
    m_fileList = new QListWidget;
    m_fileList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_bAddFiles = new QPushButton(u("添加文件…"));
    m_bAddFolder = new QPushButton(u("添加文件夹…"));
    m_recursive = new QCheckBox(u("包含子文件夹"));
    m_recursive->setChecked(true);
    m_bRemove = new QPushButton(u("移除所选"));
    m_bClear = new QPushButton(u("清空"));
    auto *fileButtons = new QHBoxLayout;
    fileButtons->addWidget(m_bAddFiles);
    fileButtons->addWidget(m_bAddFolder);
    fileButtons->addWidget(m_recursive);
    fileButtons->addStretch(1);
    fileButtons->addWidget(m_bRemove);
    fileButtons->addWidget(m_bClear);
    auto *fileBox = new QGroupBox(u("文件（.tdms 原始波形重新拟合；.txt 拟合结果 fit_ / rejected_ 重新筛选统计）"));
    auto *fv = new QVBoxLayout(fileBox);
    fv->addWidget(m_fileList, 1);
    fv->addLayout(fileButtons);

    // ---- 参数 ----
    m_averages = new QSpinBox;
    m_averages->setRange(1, crds::kMaxAverages);
    m_averages->setValue(1);
    m_averages->setToolTip(u("原始波形叠加平均条数；文件里存的已是平均后波形（录制时选“平均后波形”）时填 1"));
    m_r2 = new QDoubleSpinBox;
    m_r2->setRange(0.5, 1.0);
    m_r2->setDecimals(5);
    m_r2->setSingleStep(0.001);
    m_r2->setValue(0.995);
    m_tau0 = new QDoubleSpinBox;
    m_tau0->setRange(0.0, 1e6);
    m_tau0->setDecimals(3);
    m_tau0->setSuffix(u(" µs"));
    m_tau0->setToolTip(u("空腔 τ0：0 时不计算吸收系数、损耗和浓度（TXT 文件保留文件里的值）"));
    m_bPull = new QPushButton(u("取参数页的 R² 门限和 τ0"));
    m_dtOverride = new QDoubleSpinBox;
    m_dtOverride->setRange(0.0, 1000.0);
    m_dtOverride->setDecimals(4);
    m_dtOverride->setSuffix(u(" µs"));
    m_dtOverride->setSpecialValueText(u("按文件"));
    m_dtOverride->setToolTip(u("文件缺少 wf_increment 属性或属性不对时手动指定采样间隔"));
    m_preTrigOverride = new QSpinBox;
    m_preTrigOverride->setRange(-1, crds::kMaxRecordLength);
    m_preTrigOverride->setValue(-1);
    m_preTrigOverride->setSpecialValueText(u("按文件"));
    m_recLenOverride = new QSpinBox;
    m_recLenOverride->setRange(0, crds::kMaxRecordLength);
    m_recLenOverride->setValue(0);
    m_recLenOverride->setSpecialValueText(u("按文件"));

    auto *paramBox = new QGroupBox(u("参数"));
    auto *pf = new QFormLayout(paramBox);
    pf->addRow(u("叠加平均条数"), m_averages);
    pf->addRow(u("R² 有效阈值"), m_r2);
    pf->addRow(u("空腔 τ0（0=不反演）"), m_tau0);
    pf->addRow(QString(), m_bPull);
    pf->addRow(u("采样间隔覆盖"), m_dtOverride);
    pf->addRow(u("触发前点数覆盖"), m_preTrigOverride);
    pf->addRow(u("每条点数覆盖"), m_recLenOverride);
    auto *note = new QLabel(u("拟合区间、去毛刺、腔长、样品、kPeak、分组大小、卡尔曼取自“参数设置”页（开始分析时读取）"));
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#666;"));
    pf->addRow(note);

    // ---- 运行 ----
    m_bStart = new QPushButton(u("▶ 开始分析"));
    m_bCancel = new QPushButton(u("取消"));
    m_bExport = new QPushButton(u("导出 Excel…"));
    m_progress = new QProgressBar;
    m_progress->setRange(0, 1000);
    m_progress->setValue(0);
    m_progress->setTextVisible(false);
    m_status = new QLabel(u("就绪"));
    m_status->setWordWrap(true);
    auto *runRow = new QHBoxLayout;
    runRow->addWidget(m_bStart);
    runRow->addWidget(m_bCancel);
    runRow->addWidget(m_progress, 1);
    runRow->addWidget(m_bExport);

    // ---- 结果 ----
    m_summary = new QPlainTextEdit;
    m_summary->setReadOnly(true);
    m_tFiles = makeTable({u("编号"), u("文件"), u("类型"), u("状态"), u("条数"), u("分析"), u("有效"), u("R² 剔除"),
                          u("拟合失败"), u("说明 / 错误")});
    m_tRows = makeTable({u("文件"), u("序号"), u("时间"), u("波数 (cm⁻¹)"), u("扫描周期"), u("扫描点"), u("τ (µs)"),
                         u("R²"), u("SNR"), u("有效"), u("α (cm⁻¹)"), u("浓度 (ppm)"), u("卡尔曼 (ppm)"), u("说明")});
    m_tGroups = makeTable({u("文件"), u("时间"), u("扫描周期"), u("扫描点"), u("波数 (cm⁻¹)"), u("n"), u("τ 均值 (µs)"),
                           u("τ 标准差 (µs)"), u("α 均值 (cm⁻¹)"), u("α 标准差 (cm⁻¹)")});
    m_resultTabs = new QTabWidget;
    m_resultTabs->addTab(m_summary, u("汇总"));
    m_resultTabs->addTab(m_tFiles, u("文件"));
    m_resultTabs->addTab(m_tRows, u("拟合结果"));
    m_resultTabs->addTab(m_tGroups, u("分组统计"));

    auto *top = new QWidget;
    auto *th = new QHBoxLayout(top);
    th->setContentsMargins(0, 0, 0, 0);
    th->addWidget(fileBox, 3);
    th->addWidget(paramBox, 2);
    auto *bottom = new QWidget;
    auto *bv = new QVBoxLayout(bottom);
    bv->setContentsMargins(0, 0, 0, 0);
    bv->addLayout(runRow);
    bv->addWidget(m_status);
    bv->addWidget(m_resultTabs, 1);
    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(top);
    split->addWidget(bottom);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(4, 4, 4, 4);
    v->addWidget(split);

    m_timer = new QTimer(this);
    m_timer->setInterval(100);
    connect(m_timer, &QTimer::timeout, this, &BatchPage::poll);

    connect(m_bAddFiles, &QPushButton::clicked, this, &BatchPage::addFiles);
    connect(m_bAddFolder, &QPushButton::clicked, this, &BatchPage::addFolder);
    connect(m_bRemove, &QPushButton::clicked, this, &BatchPage::removeSelected);
    connect(m_bClear, &QPushButton::clicked, this, &BatchPage::clearFiles);
    connect(m_bPull, &QPushButton::clicked, this, &BatchPage::pullFromParamPage);
    connect(m_bStart, &QPushButton::clicked, this, &BatchPage::startBatch);
    connect(m_bCancel, &QPushButton::clicked, this, &BatchPage::cancelBatch);
    connect(m_bExport, &QPushButton::clicked, this, &BatchPage::exportExcel);
    connect(m_fileList, &QListWidget::itemSelectionChanged, this, &BatchPage::updateUi);

    QSettings s;
    m_lastDir = s.value(QStringLiteral("batch/lastDir")).toString();
    m_averages->setValue(qBound(1, s.value(QStringLiteral("batch/averages"), 1).toInt(), crds::kMaxAverages));
    m_recursive->setChecked(s.value(QStringLiteral("batch/recursive"), true).toBool());
    updateUi();
}

BatchPage::~BatchPage()
{
    m_timer->stop();
    m_runner->cancel();
    m_runner->wait();
    QSettings s;
    s.setValue(QStringLiteral("batch/lastDir"), m_lastDir);
    s.setValue(QStringLiteral("batch/averages"), m_averages->value());
    s.setValue(QStringLiteral("batch/recursive"), m_recursive->isChecked());
}

void BatchPage::setParamsProvider(ParamsProvider provider)
{
    m_provider = std::move(provider);
    pullFromParamPage();
}

bool BatchPage::busy() const
{
    return m_runner->running() || m_timer->isActive();
}

void BatchPage::pullFromParamPage()
{
    if (!m_provider)
        return;
    const crds::ProcParams p = m_provider();
    m_r2->setValue(p.r2Threshold);
    m_tau0->setValue(p.phys.tau0_us > 0.0 ? p.phys.tau0_us : 0.0);
}

void BatchPage::appendPaths(const std::vector<std::string> &paths)
{
    const size_t before = m_paths.size();
    const size_t added =
        crds::batch::appendUnique(m_paths, paths, crds::batch::platformUsesWindowsPathRules());
    for (size_t i = before; i < m_paths.size(); ++i) {
        auto *it = new QListWidgetItem(displayPath(m_paths[i]));
        it->setToolTip(displayPath(m_paths[i]));
        m_fileList->addItem(it);
    }
    const size_t dup = paths.size() - added;
    m_status->setText(dup > 0 ? u("已添加 %1 个文件（%2 个已在列表中，未重复添加），共 %3 个")
                                    .arg(static_cast<qulonglong>(added))
                                    .arg(static_cast<qulonglong>(dup))
                                    .arg(static_cast<qulonglong>(m_paths.size()))
                              : u("已添加 %1 个文件，共 %2 个")
                                    .arg(static_cast<qulonglong>(added))
                                    .arg(static_cast<qulonglong>(m_paths.size())));
    updateUi();
}

void BatchPage::addFiles()
{
    const QStringList picked = QFileDialog::getOpenFileNames(
        this, u("选择要分析的文件"), m_lastDir,
        u("TDMS 原始波形或拟合结果 (*.tdms *.txt);;TDMS 原始波形 (*.tdms);;拟合结果 (*.txt);;所有文件 (*)"));
    if (picked.isEmpty())
        return;
    m_lastDir = QFileInfo(picked.front()).absolutePath();
    std::vector<std::string> paths;
    paths.reserve(static_cast<size_t>(picked.size()));
    for (const QString &p : picked)
        paths.push_back(QDir::cleanPath(p).toUtf8().toStdString());  // 按 UTF-8 传路径（中文路径）
    appendPaths(paths);
}

void BatchPage::addFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, u("选择数据文件夹"), m_lastDir);
    if (dir.isEmpty())
        return;
    m_lastDir = dir;
    crds::batch::CollectResult cr;
    std::string err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = crds::batch::collectBatchFiles(QDir::cleanPath(dir).toUtf8().toStdString(),
                                                   m_recursive->isChecked(), &cr, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, u("添加文件夹"), qs(err));
        return;
    }
    if (cr.files.empty()) {
        QMessageBox::information(this, u("添加文件夹"),
                                 u("文件夹里没有可导入的文件（.tdms 或 fit_ / rejected_ 拟合结果 .txt）%1")
                                     .arg(cr.statsSkipped > 0 ? u("；已跳过 %1 个分组统计文件 stats_*.txt")
                                                                    .arg(static_cast<qulonglong>(cr.statsSkipped))
                                                              : QString()));
        return;
    }
    appendPaths(cr.files);
    if (cr.statsSkipped > 0)
        m_status->setText(m_status->text()
                          + u("；跳过 %1 个分组统计文件 stats_*.txt（没有逐条 τ，不能导入）")
                                .arg(static_cast<qulonglong>(cr.statsSkipped)));
}

void BatchPage::removeSelected()
{
    std::set<int> rows;
    const QList<QListWidgetItem *> sel = m_fileList->selectedItems();
    for (QListWidgetItem *it : sel)
        rows.insert(m_fileList->row(it));
    for (auto r = rows.rbegin(); r != rows.rend(); ++r) {
        if (*r < 0 || static_cast<size_t>(*r) >= m_paths.size())
            continue;
        m_paths.erase(m_paths.begin() + *r);
        delete m_fileList->takeItem(*r);
    }
    updateUi();
}

void BatchPage::clearFiles()
{
    m_paths.clear();
    m_fileList->clear();
    updateUi();
}

crds::batch::BatchParams BatchPage::currentParams() const
{
    crds::batch::BatchParams p;
    if (m_provider)
        p.proc = m_provider();
    p.proc.r2Threshold = m_r2->value();
    p.proc.phys.tau0_us = m_tau0->value();
    p.averages = m_averages->value();
    p.dtOverride_s = m_dtOverride->value() * 1e-6;
    p.preTriggerOverride = m_preTrigOverride->value();
    p.recordLengthOverride = m_recLenOverride->value();
    return p;
}

void BatchPage::startBatch()
{
    if (m_runner->running())
        return;
    const crds::batch::BatchParams p = currentParams();
    std::string err;
    if (!m_runner->start(m_paths, p, &err)) {
        QMessageBox::warning(this, u("无法开始分析"), qs(err));
        return;
    }
    m_resultParams = p;
    m_result.reset();
    m_tFiles->setRowCount(0);
    m_tRows->setRowCount(0);
    m_tGroups->setRowCount(0);
    m_summary->clear();
    m_progress->setValue(0);
    m_status->setText(u("分析中…"));
    emit logMessage(1, u("离线批量分析开始：%1 个文件，平均 %2 条，R² 门限 %3，τ0 %4 µs")
                           .arg(static_cast<qulonglong>(m_paths.size()))
                           .arg(p.averages)
                           .arg(p.proc.r2Threshold, 0, 'f', 5)
                           .arg(p.proc.phys.tau0_us, 0, 'f', 3));
    m_timer->start();
    updateUi();
}

void BatchPage::cancelBatch()
{
    if (!m_runner->running())
        return;
    m_runner->cancel();
    m_status->setText(u("正在取消：当前这一条处理完后停止，已得到的结果保留…"));
    m_bCancel->setEnabled(false);
}

void BatchPage::poll()
{
    crds::batch::BatchResult r;
    if (m_runner->takeResult(&r)) {
        m_timer->stop();
        m_result = std::make_unique<crds::batch::BatchResult>(std::move(r));
        m_progress->setValue(m_result->summary.cancelled ? m_progress->value() : 1000);
        showResult();
        updateUi();
        return;
    }
    const crds::batch::BatchProgress pg = m_runner->progress();
    m_progress->setValue(crds::batch::overallPermille(pg));
    if (m_bCancel->isEnabled() && pg.fileCount > 0) {
        QString line = u("文件 %1 / %2：%3")
                           .arg(static_cast<qulonglong>(pg.fileIndex + 1))
                           .arg(static_cast<qulonglong>(pg.fileCount))
                           .arg(QFileInfo(qs(pg.path)).fileName());
        if (pg.total > 0)
            line += u("（%1 / %2 条）").arg(countText(pg.done), countText(pg.total));
        else
            line += u("（读取中）");
        m_status->setText(line);
    }
}

void BatchPage::showResult()
{
    const crds::batch::BatchResult &r = *m_result;
    const crds::batch::BatchSummary &s = r.summary;

    if (!r.paramError.empty()) {
        m_status->setText(u("分析未进行：%1").arg(qs(r.paramError)));
        emit logMessage(3, u("离线批量分析失败：%1").arg(qs(r.paramError)));
        return;
    }

    // ---- 汇总 ----
    QStringList lines;
    lines << u("文件 %1 个：完成 %2，失败 %3，未处理 %4%5")
                 .arg(static_cast<qulonglong>(s.files))
                 .arg(static_cast<qulonglong>(s.filesOk))
                 .arg(static_cast<qulonglong>(s.filesFailed))
                 .arg(static_cast<qulonglong>(s.filesSkipped))
                 .arg(s.cancelled ? u("（已取消）") : QString());
    lines << u("分析 %1 条：有效 %2，R² 剔除 %3，拟合失败 %4")
                 .arg(countText(s.analyzed), countText(s.valid), countText(s.rejected), countText(s.failed));
    if (s.valid > 0) {
        lines << u("τ 均值 %1 µs，标准差 %2 µs").arg(num(s.tauMean_us, 4), num(s.tauStd_us, 4));
        lines << u("α 均值 %1 cm⁻¹，标准差 %2 cm⁻¹").arg(num(s.alphaMean_cm, 4, 'e'), num(s.alphaStd_cm, 4, 'e'));
        lines << u("浓度均值 %1 ppm，标准差 %2 ppm").arg(num(s.concMean_ppm, 4), num(s.concStd_ppm, 4));
        lines << u("R² 均值 %1，SNR 均值 %2").arg(num(s.r2Mean, 6), num(s.snrMean, 1));
    } else {
        lines << u("没有通过 R² 筛选的有效拟合");
    }
    lines << QString();
    lines << u("参数：平均 %1 条，R² 门限 %2，τ0 %3 µs，分组大小 %4")
                 .arg(m_resultParams.averages)
                 .arg(m_resultParams.proc.r2Threshold, 0, 'f', 5)
                 .arg(m_resultParams.proc.phys.tau0_us, 0, 'f', 3)
                 .arg(m_resultParams.proc.phys.repeatGroups);
    m_summary->setPlainText(lines.join(QLatin1Char('\n')));

    // ---- 文件 ----
    m_tFiles->setUpdatesEnabled(false);
    m_tFiles->setRowCount(static_cast<int>(std::min(r.files.size(), kMaxShownRows)));
    for (int i = 0; i < m_tFiles->rowCount(); ++i) {
        const crds::batch::BatchFileResult &f = r.files[static_cast<size_t>(i)];
        const QString path = displayPath(f.path);
        QString msg = qs(f.error);
        if (!f.note.empty())
            msg = msg.isEmpty() ? qs(f.note) : msg + u("；") + qs(f.note);
        setCell(m_tFiles, i, 0, QString::number(i + 1));
        setCell(m_tFiles, i, 1, path, path);
        setCell(m_tFiles, i, 2, QString::fromUtf8(crds::batch::fileKindName(f.kind)));
        setCell(m_tFiles, i, 3, fileStatus(f));
        setCell(m_tFiles, i, 4, countText(f.waveforms));
        setCell(m_tFiles, i, 5, countText(f.analyzed));
        setCell(m_tFiles, i, 6, countText(f.valid));
        setCell(m_tFiles, i, 7, countText(f.rejected));
        setCell(m_tFiles, i, 8, countText(f.failed));
        setCell(m_tFiles, i, 9, msg, msg);
    }
    m_tFiles->resizeColumnsToContents();
    m_tFiles->setUpdatesEnabled(true);

    // ---- 拟合结果 ----
    const auto fileTip = [&r](size_t fi) {
        return fi < r.files.size() ? displayPath(r.files[fi].path) : QString();
    };
    m_tRows->setUpdatesEnabled(false);
    m_tRows->setRowCount(static_cast<int>(std::min(r.rows.size(), kMaxShownRows)));
    for (int i = 0; i < m_tRows->rowCount(); ++i) {
        const crds::batch::BatchRow &br = r.rows[static_cast<size_t>(i)];
        const crds::FitRow &fr = br.row;
        setCell(m_tRows, i, 0, QString::number(static_cast<qulonglong>(br.fileIndex + 1)), fileTip(br.fileIndex));
        setCell(m_tRows, i, 1, countText(br.index + 1));
        setCell(m_tRows, i, 2, timeText(fr.hostTimeMs));
        setCell(m_tRows, i, 3, num(fr.wavenumber, 4));
        setCell(m_tRows, i, 4, countText(fr.scanCycle));
        setCell(m_tRows, i, 5, QString::number(fr.scanIndex));
        if (br.fitOk) {
            setCell(m_tRows, i, 6, num(fr.tau_us, 4));
            setCell(m_tRows, i, 7, num(fr.r2, 6));
            setCell(m_tRows, i, 8, num(fr.snr, 1));
            setCell(m_tRows, i, 9, fr.valid ? u("是") : u("否"));
            setCell(m_tRows, i, 10, num(fr.alpha_cm, 4, 'e'));
            setCell(m_tRows, i, 11, num(fr.conc_ppm, 4));
            setCell(m_tRows, i, 12, num(fr.concKalman_ppm, 4));
        } else {
            setCell(m_tRows, i, 9, u("拟合失败"));
        }
        setCell(m_tRows, i, 13, qs(br.why), qs(br.why));
    }
    m_tRows->resizeColumnsToContents();
    m_tRows->setUpdatesEnabled(true);

    // ---- 分组统计 ----
    m_tGroups->setUpdatesEnabled(false);
    m_tGroups->setRowCount(static_cast<int>(std::min(r.groups.size(), kMaxShownRows)));
    for (int i = 0; i < m_tGroups->rowCount(); ++i) {
        const crds::batch::BatchGroup &bg = r.groups[static_cast<size_t>(i)];
        const crds::GroupRow &g = bg.group;
        setCell(m_tGroups, i, 0, QString::number(static_cast<qulonglong>(bg.fileIndex + 1)), fileTip(bg.fileIndex));
        setCell(m_tGroups, i, 1, timeText(g.hostTimeMs));
        setCell(m_tGroups, i, 2, countText(g.scanCycle));
        setCell(m_tGroups, i, 3, QString::number(g.scanIndex));
        setCell(m_tGroups, i, 4, num(g.wavenumber, 4));
        setCell(m_tGroups, i, 5, countText(g.n));
        setCell(m_tGroups, i, 6, num(g.tauMean_us, 4));
        setCell(m_tGroups, i, 7, num(g.tauStd_us, 4));
        setCell(m_tGroups, i, 8, num(g.alphaMean_cm, 4, 'e'));
        setCell(m_tGroups, i, 9, num(g.alphaStd_cm, 4, 'e'));
    }
    m_tGroups->resizeColumnsToContents();
    m_tGroups->setUpdatesEnabled(true);

    QString st = s.cancelled ? u("已取消：保留已得到的结果") : u("分析完成");
    st += u("。文件 %1 个（失败 %2），有效拟合 %3 条")
              .arg(static_cast<qulonglong>(s.files))
              .arg(static_cast<qulonglong>(s.filesFailed))
              .arg(countText(s.valid));
    if (r.rows.size() > kMaxShownRows || r.groups.size() > kMaxShownRows || r.files.size() > kMaxShownRows)
        st += u("。结果表只显示前 %1 行，导出 Excel 包含全部").arg(static_cast<qulonglong>(kMaxShownRows));
    m_status->setText(st);
    m_resultTabs->setCurrentWidget(s.filesFailed > 0 ? static_cast<QWidget *>(m_tFiles)
                                                     : static_cast<QWidget *>(m_summary));
    emit logMessage(s.filesFailed > 0 ? 2 : 1, u("离线批量分析%1：%2").arg(s.cancelled ? u("已取消") : u("完成"), st));
    for (const crds::batch::BatchFileResult &f : r.files) {
        if (!f.ok && !f.skipped)
            emit logMessage(2, qs(f.error));
    }
}

void BatchPage::exportExcel()
{
    if (!m_result || !m_result->paramError.empty())
        return;
    const QString name = u("批量分析_%1.xlsx").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString path = QFileDialog::getSaveFileName(this, u("导出 Excel"), QDir(m_lastDir).filePath(name),
                                                u("Excel 工作簿 (*.xlsx)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QStringLiteral(".xlsx"), Qt::CaseInsensitive))
        path += QStringLiteral(".xlsx");
    m_lastDir = QFileInfo(path).absolutePath();
    std::string err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = crds::batch::exportXlsx(*m_result, m_resultParams, path.toUtf8().toStdString(), &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, u("导出 Excel 失败"), qs(err));
        emit logMessage(3, u("导出 Excel 失败：%1").arg(qs(err)));
        return;
    }
    m_status->setText(u("已导出：%1").arg(QDir::toNativeSeparators(path)));
    emit logMessage(1, u("离线批量分析结果已导出：%1").arg(QDir::toNativeSeparators(path)));
}

void BatchPage::updateUi()
{
    const bool run = busy();
    m_bAddFiles->setEnabled(!run);
    m_bAddFolder->setEnabled(!run);
    m_recursive->setEnabled(!run);
    m_bRemove->setEnabled(!run && !m_fileList->selectedItems().isEmpty());
    m_bClear->setEnabled(!run && !m_paths.empty());
    m_averages->setEnabled(!run);
    m_r2->setEnabled(!run);
    m_tau0->setEnabled(!run);
    m_bPull->setEnabled(!run && static_cast<bool>(m_provider));
    m_dtOverride->setEnabled(!run);
    m_preTrigOverride->setEnabled(!run);
    m_recLenOverride->setEnabled(!run);
    m_bStart->setEnabled(!run && !m_paths.empty());
    m_bCancel->setEnabled(run);
    m_bExport->setEnabled(!run && m_result && m_result->paramError.empty());
}
