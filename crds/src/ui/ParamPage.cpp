#include "ParamPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <cmath>

namespace {

QString u(const char *s)
{
    return QString::fromUtf8(s);
}

QFormLayout *group(QBoxLayout *parent, const QString &title)
{
    auto *g = new QGroupBox(title);
    auto *f = new QFormLayout(g);
    f->setLabelAlignment(Qt::AlignRight);
    parent->addWidget(g);
    return f;
}

// “查找设备”按钮的对象名：只在类型选 NI-DAQmx 时可用（updateDeviceWidgets）
const char kFindDevButton[] = "findDevButton";

} // namespace

ParamPage::ParamPage(QWidget *parent) : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *content = new QWidget;
    auto *cols = new QHBoxLayout(content);
    auto *left = new QVBoxLayout;
    auto *mid = new QVBoxLayout;
    auto *right = new QVBoxLayout;
    cols->addLayout(left, 1);
    cols->addLayout(mid, 1);
    cols->addLayout(right, 1);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    const crds::AcqConfig ac;
    const crds::ProcParams pp;
    const crds::SimParams sp;
    const crds::alarm::Config al;

    // ---- 采集卡（规格书 3.2-1：按序列号识别、多卡切换）----
    QFormLayout *f = group(left, u("采集卡"));
    m_devKind = new QComboBox;
    // 下标顺序固定（模板里存的是下标）：0 仿真卡，1 NI-DAQmx
    m_devKind->addItem(u("仿真卡"), QString::fromLatin1(crds::digitizerKindKey(crds::DigitizerKind::Sim)));
    m_devKind->addItem(u("NI-DAQmx（PCIe-6363 样机）"),
                       QString::fromLatin1(crds::digitizerKindKey(crds::DigitizerKind::Daqmx)));
    m_fields.insert(QStringLiteral("dev.kind"), m_devKind);
    f->addRow(u("类型"), m_devKind);
    m_devSerial = new QLineEdit;
    m_devSerial->setPlaceholderText(u("空 = 第一张卡；如 0x1A2B3C4D"));
    m_devSerial->setToolTip(u("按 NI MAX 显示的十六进制序列号填写，建议加 0x 前缀"));
    m_fields.insert(QStringLiteral("dev.serial"), m_devSerial);
    auto *findDev = new QPushButton(u("查找设备"));
    // 仿真卡不经过 NI 驱动：类型选仿真卡时按钮不可用，避免在没装 NI-DAQmx 的电脑上弹出驱动错误
    findDev->setObjectName(QString::fromLatin1(kFindDevButton));
    findDev->setToolTip(u("列出本机的 NI-DAQmx 设备（类型选 NI-DAQmx 时可用，需要安装 NI-DAQmx 驱动）"));
    auto *serialRow = new QHBoxLayout;
    serialRow->addWidget(m_devSerial, 1);
    serialRow->addWidget(findDev);
    f->addRow(u("序列号"), serialRow);
    connect(findDev, &QPushButton::clicked, this, &ParamPage::listDevicesRequested);
    m_devTtlWave = check(f, "dev.ttlWave", u("同时采 TTL 波形（ai1）"), false);
    m_devTtlWave->setToolTip(u("TTL 始终接 PFI0 作触发；勾选后另用 ai1 采 TTL 波形供显示，"
                               "6363 两路平分采样率，每路最高 0.5 MS/s"));
    auto *devHint = new QLabel(u("更换后在“硬件自检”或“开始采集”时生效"));
    devHint->setStyleSheet(QStringLiteral("color:#777;"));
    f->addRow(QString(), devHint);
    connect(m_devKind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateDeviceWidgets(); });

    // ---- 采集 ----
    f = group(left, u("采集参数"));
    dbl(f, "acq.sampleRate", u("采样速率"), 0.001, 80.0, ac.sampleRate / 1e6, 3, u(" MSa/s"));
    integer(f, "acq.recordLength", u("单次采集点数"), 16, crds::kMaxRecordLength, ac.recordLength);
    integer(f, "acq.preTrigger", u("触发前点数"), 0, crds::kMaxRecordLength, ac.preTrigger);
    integer(f, "acq.averages", u("叠加平均次数"), 1, crds::kMaxAverages, ac.averages);
    m_edge = new QComboBox;
    m_edge->addItem(u("上升沿"));
    m_edge->addItem(u("下降沿"));
    m_fields.insert(QStringLiteral("acq.edge"), m_edge);
    f->addRow(u("触发边沿"), m_edge);
    dbl(f, "acq.triggerLevel", u("触发阈值"), -10.0, 10.0, ac.triggerLevel, 3, u(" V"));
    dbl(f, "acq.eventRate", u("衰荡重复频率（仿真）"), 1.0, 100000.0, ac.eventRate, 0, u(" Hz"));

    // ---- 预处理 ----
    f = group(left, u("信号预处理"));
    check(f, "dsp.despike", u("自动去毛刺"), pp.despike);
    dbl(f, "dsp.hampelK", u("毛刺阈值（×σ）"), 2.0, 20.0, pp.hampelK, 1);
    dbl(f, "dsp.guard", u("关断后跳过"), 0.0, 100.0, pp.window.guard_us, 2, u(" µs"));
    check(f, "dsp.manual", u("手动裁剪拟合区间"), pp.window.manual);
    dbl(f, "dsp.manualStart", u("区间起点（相对触发）"), -1e6, 1e6, pp.window.manualStart_us, 2, u(" µs"));
    dbl(f, "dsp.manualEnd", u("区间终点（相对触发）"), -1e6, 1e6, pp.window.manualEnd_us, 2, u(" µs"));

    // ---- 拟合与报警 ----
    f = group(left, u("拟合与报警"));
    dbl(f, "fit.r2", u("R² 有效阈值"), 0.5, 1.0, pp.r2Threshold, 5);
    QDoubleSpinBox *snr = dbl(f, "fit.snr", u("SNR 报警阈值"), 0.0, 1e6, pp.snrThreshold, 1);
    snr->setToolTip(u("低于此值的拟合算“不合格”：连续低 SNR 提示调光路，也用于“光路失锁”报警"));
    dbl(f, "fit.kalmanQ", u("卡尔曼过程噪声 Q"), 0.0, 1e6, pp.kalmanQ, 4, u(" ppm²"));
    dbl(f, "fit.kalmanR", u("卡尔曼测量噪声 R"), 1e-6, 1e6, pp.kalmanR, 4, u(" ppm²"));

    // ---- 物理常量 ----
    f = group(mid, u("物理参数"));
    dbl(f, "phys.L", u("腔长"), 0.001, 100.0, pp.phys.cavityLength_m, 4, u(" m"));
    dbl(f, "phys.n", u("样品折射率"), 1.0, 5.0, pp.phys.sampleIndex, 4);
    dbl(f, "phys.d", u("样品厚度"), 0.0, 1000.0, pp.phys.sampleThickness_m * 1e3, 3, u(" mm"));
    sciEdit(f, "phys.resp", u("探测器响应 (V/W)"), pp.phys.detectorResponse_V_per_W);
    sciEdit(f, "phys.frontT", u("前腔镜透射率"), pp.phys.frontMirrorT);
    m_tau0 = dbl(f, "phys.tau0", u("空腔 τ0（0=未标定）"), 0.0, 1e6, pp.phys.tau0_us, 3, u(" µs"));
    m_tau0->setToolTip(u("空腔标定值只用于标定时实际使用的那张采集卡（按类型和实际序列号区分），"
                         "换到其他采集卡时自动清零"));
    // τ0 是在哪张采集卡上标定的（crds::calibrationKeyOf）：不显示，随参数存进 QSettings 和模板
    m_tau0Key = new QLineEdit(this);
    m_tau0Key->hide();
    m_fields.insert(QStringLiteral("phys.tau0Key"), m_tau0Key);
    // 手动修改 τ0：视为参数页当前所选采集卡的标定值。程序回填和加载设置 / 模板时屏蔽信号，不走这里
    connect(m_tau0, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_tau0Key->setText(v > 0.0 ? manualTau0Key() : QString()); });
    sciEdit(f, "phys.kPeak", u("峰值吸收系数 (cm⁻¹/ppm)"), pp.phys.kPeak);
    integer(f, "phys.groups", u("重复测量组数"), 1, 100000, pp.phys.repeatGroups);

    // ---- 存储 ----
    f = group(mid, u("数据存储"));
    m_root = new QLineEdit(QDir::toNativeSeparators(
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/CRDS_data")));
    m_fields.insert(QStringLiteral("store.root"), m_root);
    auto *browse = new QPushButton(u("…"));
    browse->setFixedWidth(30);
    auto *rootRow = new QHBoxLayout;
    rootRow->addWidget(m_root, 1);
    rootRow->addWidget(browse);
    f->addRow(u("根目录"), rootRow);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, u("选择数据根目录"), m_root->text());
        if (!dir.isEmpty())
            m_root->setText(QDir::toNativeSeparators(dir));
    });
    m_sample = new QLineEdit(QStringLiteral("S001"));
    m_fields.insert(QStringLiteral("store.sample"), m_sample);
    f->addRow(u("样品编号"), m_sample);
    // 原始波形 TDMS（S2.4b）：下标顺序与 crds::RawTdmsMode 一致，存模板时按下标保存
    m_rawTdms = new QComboBox;
    m_rawTdms->addItem(u("不保存"));
    m_rawTdms->addItem(u("平均后波形（每次拟合一条）"));
    m_rawTdms->addItem(u("每条原始波形（数据量大）"));
    m_rawTdms->setToolTip(u("与 TXT 结果存在同一目录，文件名 raw_时间.tdms；开始录制时生效。\n"
                            "平均后波形为去毛刺前的数据，离线批量分析时平均次数填 1；\n"
                            "每条原始波形按 4 字节/点计，例如 4000 点 × 500 次/秒约 8 MB/s"));
    m_fields.insert(QStringLiteral("store.rawTdms"), m_rawTdms);
    f->addRow(u("原始波形 TDMS"), m_rawTdms);
    QSpinBox *maxMb = integer(f, "store.rawTdmsMaxMB", u("单个 TDMS 上限"), 16, 4096, 512, u(" MB"));
    maxMb->setToolTip(u("超过后自动分卷（_p2、_p3…）；波形点数、采样率、触发位置或平均次数变化时也会分卷"));

    // ---- 报警（规格书 3.11-3，S2.8b-2a；判定规则见 docs/alarm-backup.md）----
    f = group(mid, u("报警（声光 + 弹窗）"));
    check(f, "alarm.concHighOn", u("浓度超上限报警"), al.concHighEnabled);
    dbl(f, "alarm.concHigh", u("浓度上限"), -1e6, 1e9, al.concHigh_ppm, 3, u(" ppm"));
    check(f, "alarm.concLowOn", u("浓度低于下限报警"), al.concLowEnabled);
    dbl(f, "alarm.concLow", u("浓度下限"), -1e6, 1e9, al.concLow_ppm, 3, u(" ppm"));
    QDoubleSpinBox *hyst = dbl(f, "alarm.concHyst", u("恢复回差"), 0.0, 1e6, al.concHysteresis_ppm, 3, u(" ppm"));
    hyst->setToolTip(u("报警后要回到 [下限 + 回差, 上限 − 回差] 以内才恢复，避免在限值附近反复报警"));
    integer(f, "alarm.concN", u("连续超限点数"), 1, 100000, al.concConsecutive);
    // 下标与 crds::alarm::ConcSource 一致（模板里存的是下标）：0 卡尔曼平滑，1 未平滑
    m_alarmConc = new QComboBox;
    m_alarmConc->addItem(u("卡尔曼平滑后的浓度"));
    m_alarmConc->addItem(u("未平滑的浓度"));
    m_alarmConc->setToolTip(u("固定波长：每次有效拟合一个点；波长扫描：每个扫描周期一个点。\n"
                              "τ0 未标定或空腔标定中不判浓度"));
    m_fields.insert(QStringLiteral("alarm.concSource"), m_alarmConc);
    f->addRow(u("判定用浓度"), m_alarmConc);
    check(f, "alarm.lockOn", u("光路失锁报警"), al.lockEnabled);
    integer(f, "alarm.lockBad", u("连续不合格拟合"), 1, 100000, al.lockBadFits, u(" 次"));
    integer(f, "alarm.lockRecover", u("恢复需连续合格"), 1, 100000, al.lockRecoverFits, u(" 次"));
    dbl(f, "alarm.lockTimeout", u("无合格拟合超时"), 1.0, 86400.0, static_cast<double>(al.lockNoGoodFitMs) / 1000.0,
        1, u(" s"));
    check(f, "alarm.acqOn", u("采集中断报警"), al.acqEnabled);
    // 下限 2 s：接收计数约 0.5 s 送到界面一次，超时太短会在界面忙时误报
    dbl(f, "alarm.acqTimeout", u("无数据超时"), 2.0, 86400.0, static_cast<double>(al.acqNoDataMs) / 1000.0, 1,
        u(" s"));
    auto *alarmHint = new QLabel(u("“合格拟合”= 通过 R² 筛选且 SNR ≥ 左侧 SNR 报警阈值。\n点“应用参数”后生效"));
    alarmHint->setStyleSheet(QStringLiteral("color:#777;"));
    f->addRow(QString(), alarmHint);

    // ---- 仿真 ----
    f = group(right, u("仿真采集卡"));
    dbl(f, "sim.R", u("镜面反射率"), 0.9, 0.9999999, sp.mirrorR, 7);
    dbl(f, "sim.L", u("仿真腔长"), 0.01, 10.0, sp.cavityLength_m, 3, u(" m"));
    dbl(f, "sim.tOff", u("激光关断延时"), 0.0, 1000.0, sp.tOff_us, 2, u(" µs"));
    dbl(f, "sim.amp", u("信号幅值"), 0.1, 10000.0, sp.amplitude_V * 1e3, 1, u(" mV"));
    dbl(f, "sim.noise", u("噪声 σ"), 0.0, 1000.0, sp.noise_V * 1e3, 3, u(" mV"));
    dbl(f, "sim.spike", u("毛刺概率"), 0.0, 1.0, sp.spikeProb, 3);
    dbl(f, "sim.conc", u("气体浓度"), 0.0, 1e6, sp.concentration_ppm, 2, u(" ppm"));
    dbl(f, "sim.drift", u("浓度漂移幅度"), 0.0, 1e5, sp.concDriftAmp_ppm, 2, u(" ppm"));
    dbl(f, "sim.center", u("谱线中心"), 1.0, 1e5, sp.lineCenter, 4, u(" cm⁻¹"));
    dbl(f, "sim.hwhm", u("谱线半宽"), 1e-4, 100.0, sp.lineHWHM, 4, u(" cm⁻¹"));
    check(f, "sim.scan", u("波长扫描模式"), sp.scan);
    dbl(f, "sim.scanStart", u("扫描起点"), 1.0, 1e5, sp.scanStart, 4, u(" cm⁻¹"));
    dbl(f, "sim.scanStop", u("扫描终点"), 1.0, 1e5, sp.scanStop, 4, u(" cm⁻¹"));
    dbl(f, "sim.scanStep", u("扫描步长"), 1e-4, 100.0, sp.scanStep, 4, u(" cm⁻¹"));
    integer(f, "sim.fitsPerStep", u("每点测量组数"), 1, 10000, sp.fitsPerStep);

    f = group(right, u("故障注入（立即生效）"));
    check(f, "sim.faultOpen", u("通道断路"), false);
    check(f, "sim.faultTrig", u("触发丢失"), false);
    check(f, "sim.faultLost", u("采集卡掉线"), false);

    left->addStretch();
    mid->addStretch();
    right->addStretch();

    // 仿真参数改动立即生效
    for (auto it = m_fields.cbegin(); it != m_fields.cend(); ++it) {
        if (!it.key().startsWith(QStringLiteral("sim.")))
            continue;
        if (auto *c = qobject_cast<QCheckBox *>(it.value()))
            connect(c, &QCheckBox::toggled, this, &ParamPage::simParamsChanged);
        else if (auto *s = qobject_cast<QDoubleSpinBox *>(it.value()))
            connect(s, &QDoubleSpinBox::editingFinished, this, &ParamPage::simParamsChanged);
        else if (auto *s2 = qobject_cast<QSpinBox *>(it.value()))
            connect(s2, &QSpinBox::editingFinished, this, &ParamPage::simParamsChanged);
    }

    // ---- 按钮 ----
    auto *btns = new QHBoxLayout;
    auto *apply = new QPushButton(u("应用参数"));
    auto *save = new QPushButton(u("保存为模板…"));
    auto *load = new QPushButton(u("调取模板…"));
    btns->addWidget(apply);
    btns->addStretch();
    btns->addWidget(save);
    btns->addWidget(load);
    outer->addLayout(btns);
    connect(apply, &QPushButton::clicked, this, [this] {
        saveSettings();
        emit applyRequested();
    });
    connect(save, &QPushButton::clicked, this, &ParamPage::saveTemplate);
    connect(load, &QPushButton::clicked, this, &ParamPage::loadTemplate);

    loadSettings();
    updateDeviceWidgets();
}

void ParamPage::updateDeviceWidgets()
{
    const bool ni = m_devKind->currentIndex() == 1;
    m_devSerial->setEnabled(ni);
    m_devTtlWave->setEnabled(ni);
    // 仿真卡不需要查找 NI 设备（PR #30 负责人验收：选仿真卡时点“查找设备”也弹出 NI 驱动错误）
    if (auto *findDev = findChild<QPushButton *>(QString::fromLatin1(kFindDevButton)))
        findDev->setEnabled(ni);
}

QDoubleSpinBox *ParamPage::dbl(QFormLayout *f, const QString &key, const QString &label, double lo, double hi,
                               double val, int decimals, const QString &suffix)
{
    auto *w = new QDoubleSpinBox;
    w->setDecimals(decimals);
    w->setRange(lo, hi);
    w->setValue(val);
    w->setSuffix(suffix);
    w->setKeyboardTracking(false);
    w->setAccelerated(true);
    m_fields.insert(key, w);
    f->addRow(label, w);
    return w;
}

QSpinBox *ParamPage::integer(QFormLayout *f, const QString &key, const QString &label, int lo, int hi, int val,
                             const QString &suffix)
{
    auto *w = new QSpinBox;
    w->setRange(lo, hi);
    w->setValue(val);
    w->setSuffix(suffix);
    w->setKeyboardTracking(false);
    w->setAccelerated(true);
    m_fields.insert(key, w);
    f->addRow(label, w);
    return w;
}

QCheckBox *ParamPage::check(QFormLayout *f, const QString &key, const QString &label, bool val)
{
    auto *w = new QCheckBox;
    w->setChecked(val);
    m_fields.insert(key, w);
    f->addRow(label, w);
    return w;
}

QLineEdit *ParamPage::sciEdit(QFormLayout *f, const QString &key, const QString &label, double val)
{
    auto *w = new QLineEdit(QString::number(val, 'g', 8));
    auto *v = new QDoubleValidator(w);
    v->setNotation(QDoubleValidator::ScientificNotation);
    v->setLocale(QLocale::c());
    w->setValidator(v);
    m_fields.insert(key, w);
    f->addRow(label, w);
    return w;
}

double ParamPage::d(const QString &key) const
{
    auto *w = qobject_cast<QDoubleSpinBox *>(m_fields.value(key));
    return w ? w->value() : 0.0;
}

int ParamPage::i(const QString &key) const
{
    auto *w = qobject_cast<QSpinBox *>(m_fields.value(key));
    return w ? w->value() : 0;
}

bool ParamPage::b(const QString &key) const
{
    auto *w = qobject_cast<QCheckBox *>(m_fields.value(key));
    return w && w->isChecked();
}

double ParamPage::sci(const QString &key) const
{
    auto *w = qobject_cast<QLineEdit *>(m_fields.value(key));
    return w ? QLocale::c().toDouble(w->text()) : 0.0;
}

crds::DigitizerChoice ParamPage::digitizerChoice() const
{
    crds::DigitizerChoice c;
    c.kind = crds::digitizerKindFromKey(m_devKind->currentData().toString().toStdString());
    c.serial = m_devSerial->text().trimmed().toStdString();
    c.daqmx.acquireTtl = m_devTtlWave->isChecked();
    return c;
}

crds::AcqConfig ParamPage::acqConfig() const
{
    crds::AcqConfig c;
    c.sampleRate = d(QStringLiteral("acq.sampleRate")) * 1e6;
    c.recordLength = i(QStringLiteral("acq.recordLength"));
    c.preTrigger = i(QStringLiteral("acq.preTrigger"));
    c.averages = i(QStringLiteral("acq.averages"));
    c.edge = m_edge->currentIndex() == 0 ? crds::TriggerEdge::Rising : crds::TriggerEdge::Falling;
    c.triggerLevel = d(QStringLiteral("acq.triggerLevel"));
    c.eventRate = d(QStringLiteral("acq.eventRate"));
    return c;
}

crds::ProcParams ParamPage::procParams() const
{
    crds::ProcParams p;
    p.despike = b(QStringLiteral("dsp.despike"));
    p.hampelK = d(QStringLiteral("dsp.hampelK"));
    p.window.guard_us = d(QStringLiteral("dsp.guard"));
    p.window.manual = b(QStringLiteral("dsp.manual"));
    p.window.manualStart_us = d(QStringLiteral("dsp.manualStart"));
    p.window.manualEnd_us = d(QStringLiteral("dsp.manualEnd"));
    p.r2Threshold = d(QStringLiteral("fit.r2"));
    p.snrThreshold = d(QStringLiteral("fit.snr"));
    p.kalmanQ = d(QStringLiteral("fit.kalmanQ"));
    p.kalmanR = d(QStringLiteral("fit.kalmanR"));
    p.phys.cavityLength_m = d(QStringLiteral("phys.L"));
    p.phys.sampleIndex = d(QStringLiteral("phys.n"));
    p.phys.sampleThickness_m = d(QStringLiteral("phys.d")) * 1e-3;
    p.phys.detectorResponse_V_per_W = sci(QStringLiteral("phys.resp"));
    p.phys.frontMirrorT = sci(QStringLiteral("phys.frontT"));
    p.phys.tau0_us = d(QStringLiteral("phys.tau0"));
    p.phys.kPeak = sci(QStringLiteral("phys.kPeak"));
    p.phys.repeatGroups = i(QStringLiteral("phys.groups"));
    return p;
}

crds::SimParams ParamPage::simParams() const
{
    crds::SimParams s;
    s.mirrorR = d(QStringLiteral("sim.R"));
    s.cavityLength_m = d(QStringLiteral("sim.L"));
    s.tOff_us = d(QStringLiteral("sim.tOff"));
    s.amplitude_V = d(QStringLiteral("sim.amp")) * 1e-3;
    s.noise_V = d(QStringLiteral("sim.noise")) * 1e-3;
    s.spikeProb = d(QStringLiteral("sim.spike"));
    s.concentration_ppm = d(QStringLiteral("sim.conc"));
    s.concDriftAmp_ppm = d(QStringLiteral("sim.drift"));
    s.lineCenter = d(QStringLiteral("sim.center"));
    s.fixedWavenumber = s.lineCenter;
    s.lineHWHM = d(QStringLiteral("sim.hwhm"));
    s.kPeak = sci(QStringLiteral("phys.kPeak"));  // 仿真与反演用同一个标定值
    s.scan = b(QStringLiteral("sim.scan"));
    s.scanStart = d(QStringLiteral("sim.scanStart"));
    s.scanStop = d(QStringLiteral("sim.scanStop"));
    s.scanStep = d(QStringLiteral("sim.scanStep"));
    s.fitsPerStep = i(QStringLiteral("sim.fitsPerStep"));
    s.faultChannelOpen = b(QStringLiteral("sim.faultOpen"));
    s.faultTriggerLost = b(QStringLiteral("sim.faultTrig"));
    s.faultDeviceLost = b(QStringLiteral("sim.faultLost"));
    return s;
}

QString ParamPage::dataRoot() const
{
    return m_root->text();
}

QString ParamPage::sampleId() const
{
    return m_sample->text();
}

crds::RecordingOptions ParamPage::recordingOptions() const
{
    crds::RecordingOptions o;
    switch (m_rawTdms->currentIndex()) {
    case 1: o.rawTdms.mode = crds::RawTdmsMode::Averaged; break;
    case 2: o.rawTdms.mode = crds::RawTdmsMode::Raw; break;
    default: o.rawTdms.mode = crds::RawTdmsMode::Off; break;
    }
    o.rawTdms.maxFileBytes = static_cast<uint64_t>(i(QStringLiteral("store.rawTdmsMaxMB"))) * 1024u * 1024u;
    return o;
}

crds::alarm::Config ParamPage::alarmConfig() const
{
    crds::alarm::Config c;
    c.concHighEnabled = b(QStringLiteral("alarm.concHighOn"));
    c.concHigh_ppm = d(QStringLiteral("alarm.concHigh"));
    c.concLowEnabled = b(QStringLiteral("alarm.concLowOn"));
    c.concLow_ppm = d(QStringLiteral("alarm.concLow"));
    c.concHysteresis_ppm = d(QStringLiteral("alarm.concHyst"));
    c.concConsecutive = i(QStringLiteral("alarm.concN"));
    c.lockEnabled = b(QStringLiteral("alarm.lockOn"));
    c.snrThreshold = d(QStringLiteral("fit.snr"));  // 与引擎的低 SNR 提示用同一个门限
    c.lockBadFits = i(QStringLiteral("alarm.lockBad"));
    c.lockRecoverFits = i(QStringLiteral("alarm.lockRecover"));
    c.lockNoGoodFitMs = static_cast<int64_t>(std::llround(d(QStringLiteral("alarm.lockTimeout")) * 1000.0));
    c.acqEnabled = b(QStringLiteral("alarm.acqOn"));
    c.acqNoDataMs = static_cast<int64_t>(std::llround(d(QStringLiteral("alarm.acqTimeout")) * 1000.0));
    return c;
}

crds::alarm::ConcSource ParamPage::alarmConcSource() const
{
    return m_alarmConc->currentIndex() == 1 ? crds::alarm::ConcSource::Raw : crds::alarm::ConcSource::Kalman;
}

void ParamPage::setTau0us(double tau0_us, const QString &calibrationKey)
{
    {
        const QSignalBlocker block(m_tau0);  // 程序回填，不当作手动输入
        m_tau0->setValue(tau0_us);
    }
    m_tau0Key->setText(tau0_us > 0.0 ? calibrationKey : QString());
    saveSettings();
}

QString ParamPage::tau0CalibrationKey() const
{
    return m_tau0Key->text();
}

void ParamPage::setOpenedDigitizer(const crds::DigitizerChoice &choice, const QString &calibrationKey)
{
    m_openedChoice = choice;
    m_openedKey = calibrationKey;
}

QString ParamPage::manualTau0Key() const
{
    const crds::DigitizerChoice c = digitizerChoice();
    // 参数页所选就是当前打开的卡：记在实际卡名下（序列号留空时也能确定是哪张卡，PR #30 第 3 轮审查 P2）
    if (!m_openedKey.isEmpty() && crds::sameDigitizerChoice(c, m_openedChoice))
        return m_openedKey;
    // 否则按所选算；序列号留空（第一张卡）时打开前不知道是哪张，标识为空（不会被恢复使用）
    return QString::fromStdString(crds::calibrationKey(c));
}

QJsonObject ParamPage::toJson() const
{
    QJsonObject o;
    for (auto it = m_fields.cbegin(); it != m_fields.cend(); ++it) {
        if (it.key().startsWith(QStringLiteral("sim.fault")))
            continue;  // 故障注入不进模板
        QWidget *w = it.value();
        if (auto *x = qobject_cast<QDoubleSpinBox *>(w))
            o.insert(it.key(), x->value());
        else if (auto *x2 = qobject_cast<QSpinBox *>(w))
            o.insert(it.key(), x2->value());
        else if (auto *x3 = qobject_cast<QCheckBox *>(w))
            o.insert(it.key(), x3->isChecked());
        else if (auto *x4 = qobject_cast<QComboBox *>(w))
            o.insert(it.key(), x4->currentIndex());
        else if (auto *x5 = qobject_cast<QLineEdit *>(w))
            o.insert(it.key(), x5->text());
    }
    return o;
}

void ParamPage::fromJson(const QJsonObject &o)
{
    // 加载的 τ0 与它的采集卡标识一起恢复，不当作手动输入
    const QSignalBlocker blockTau0(m_tau0);
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
        QWidget *w = m_fields.value(it.key());
        if (!w)
            continue;  // 旧模板里的多余字段忽略
        if (auto *x = qobject_cast<QDoubleSpinBox *>(w))
            x->setValue(it.value().toDouble(x->value()));
        else if (auto *x2 = qobject_cast<QSpinBox *>(w))
            x2->setValue(it.value().toInt(x2->value()));
        else if (auto *x3 = qobject_cast<QCheckBox *>(w))
            x3->setChecked(it.value().toBool(x3->isChecked()));
        else if (auto *x4 = qobject_cast<QComboBox *>(w)) {
            const int idx = it.value().toInt(x4->currentIndex());
            if (idx >= 0 && idx < x4->count())  // 越界的下标（模板来自更新的版本）保持原值
                x4->setCurrentIndex(idx);
        } else if (auto *x5 = qobject_cast<QLineEdit *>(w))
            x5->setText(it.value().toString(x5->text()));
    }
    // 旧版本的设置或模板只有 τ0、没有标识：来源不明，切到真卡时会被清零
    if (o.contains(QStringLiteral("phys.tau0")) && !o.contains(QStringLiteral("phys.tau0Key")))
        m_tau0Key->clear();
}

void ParamPage::saveSettings() const
{
    QSettings s;
    s.setValue(QStringLiteral("crds/params"), QString::fromUtf8(QJsonDocument(toJson()).toJson(QJsonDocument::Compact)));
}

void ParamPage::loadSettings()
{
    QSettings s;
    const QByteArray raw = s.value(QStringLiteral("crds/params")).toString().toUtf8();
    if (raw.isEmpty())
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (doc.isObject())
        fromJson(doc.object());
}

void ParamPage::saveTemplate()
{
    const QString path = QFileDialog::getSaveFileName(this, u("保存参数模板"), QStringLiteral("crds_template.json"),
                                                      u("参数模板 (*.json)"));
    if (path.isEmpty())
        return;
    QJsonObject root;
    root.insert(QStringLiteral("type"), QStringLiteral("crds-param-template"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("params"), toJson());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, u("保存失败"), f.errorString());
        return;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

void ParamPage::loadTemplate()
{
    const QString path = QFileDialog::getOpenFileName(this, u("调取参数模板"), QString(), u("参数模板 (*.json)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, u("打开失败"), f.errorString());
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("type")).toString() != QStringLiteral("crds-param-template")) {
        QMessageBox::warning(this, u("格式错误"), u("不是 CRDS 参数模板文件"));
        return;
    }
    fromJson(root.value(QStringLiteral("params")).toObject());
    saveSettings();
    emit applyRequested();
    emit simParamsChanged();
}
