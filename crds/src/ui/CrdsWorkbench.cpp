#include "CrdsWorkbench.h"

#include "AnalysisPage.h"
#include "BatchPage.h"
#include "CrdsEngineQt.h"
#include "ParamPage.h"
#include "ScopePage.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QStringList>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include <cmath>

namespace {

QString u(const char *s)
{
    return QString::fromUtf8(s);
}

const char *kLevelName[] = {"DEBUG", "INFO", "WARN", "ERROR"};

// 当前实际打开的采集卡的标定标识：NI 卡按驱动读回的实际序列号，序列号留空（第一张卡）时也能区分
// 换了设备的情况（PR #30 第 3 轮审查 P2）；读不到序列号时为空，τ0 不会被恢复使用
std::string openedKey(CrdsEngineQt *engine)
{
    return crds::calibrationKeyOf(engine->engine().digitizer());
}

QString nowText()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
}

} // namespace

CrdsWorkbench::CrdsWorkbench(QWidget *parent) : QWidget(parent)
{
    m_engine = new CrdsEngineQt(this);
    m_scope = new ScopePage;
    m_analysis = new AnalysisPage;
    m_params = new ParamPage;
    m_batch = new BatchPage;
    // 离线分析的拟合区间、去毛刺、物理参数等取自参数页（开始分析时读取）
    m_batch->setParamsProvider([this] { return m_params->procParams(); });
    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(5000);

    auto *tb = new QToolBar;
    tb->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_aSelfTest = tb->addAction(u("硬件自检"), this, [this] { runSelfTest(false); });
    tb->addSeparator();
    m_aStart = tb->addAction(u("▶ 开始采集"), this, &CrdsWorkbench::startAcq);
    m_aStop = tb->addAction(u("■ 停止"), this, &CrdsWorkbench::stopAcq);
    tb->addSeparator();
    m_aCalib = tb->addAction(u("空腔标定"), this, &CrdsWorkbench::calibrate);
    m_aRecord = tb->addAction(u("● 录制"));
    m_aRecord->setCheckable(true);
    connect(m_aRecord, &QAction::toggled, this, &CrdsWorkbench::toggleRecording);
    // 报警灯与确认 / 复位（规格书 3.11-3）
    tb->addSeparator();
    m_alarmLamp = new QLabel;
    m_alarmLamp->setToolTip(u("浓度超限、光路失锁、采集中断报警；设置在参数页“报警”一组"));
    tb->addWidget(m_alarmLamp);
    m_aAlarmAck = tb->addAction(u("确认报警"), this, &CrdsWorkbench::acknowledgeAlarms);
    m_aAlarmAck->setToolTip(u("消音、停止闪烁；报警条件仍在时报警保持"));
    m_aAlarmReset = tb->addAction(u("复位报警"), this, &CrdsWorkbench::resetAlarms);
    m_aAlarmReset->setToolTip(u("清除全部报警和计数，重新开始判定"));
    m_status = new QLabel;
    m_status->setStyleSheet(QStringLiteral("padding-left:16px;color:#444;"));
    tb->addWidget(m_status);

    m_tabs = new QTabWidget;
    m_tabs->addTab(m_scope, u("虚拟示波器"));
    m_tabs->addTab(m_analysis, u("分析看板"));
    m_tabs->addTab(m_batch, u("离线分析"));
    m_tabs->addTab(m_params, u("参数设置"));
    m_tabs->addTab(m_log, u("系统日志"));

    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(4, 4, 4, 4);
    v->addWidget(tb);
    v->addWidget(m_tabs, 1);

    connect(m_engine, &CrdsEngineQt::frameReady, this, [this](std::shared_ptr<const crds::DisplayFrame> f) {
        // 只刷当前可见的页，省 CPU
        if (m_tabs->currentWidget() == m_scope)
            m_scope->showFrame(f);
        else if (m_tabs->currentWidget() == m_analysis)
            m_analysis->showFrame(f);
        if (crds::SimDigitizer *sim = m_engine->simDigitizer())
            m_scope->setTrueTau(sim->trueTauNow() * 1e6);
    });
    connect(m_engine, &CrdsEngineQt::rowsReady, m_analysis, &AnalysisPage::addRows);
    connect(m_engine, &CrdsEngineQt::rowsReady, this, &CrdsWorkbench::onRowsForAlarm);
    connect(m_engine, &CrdsEngineQt::spectrumReady, m_analysis, &AnalysisPage::showSpectrum);
    connect(m_engine, &CrdsEngineQt::spectrumReady, this,
            [this](const QVector<crds::GroupRow> &, double conc, double concKalman) {
                m_alarms.onSpectrum(conc, concKalman, concAvailable(), crds::nowMs());
                processAlarmEvents();
            });
    connect(m_engine, &CrdsEngineQt::statsUpdated, this, &CrdsWorkbench::onStats);
    connect(m_engine, &CrdsEngineQt::faultRaised, this, &CrdsWorkbench::onFault);
    connect(m_engine, &CrdsEngineQt::logMessage, this, &CrdsWorkbench::appendLog);
    connect(m_batch, &BatchPage::logMessage, this, &CrdsWorkbench::appendLog);
    connect(m_params, &ParamPage::applyRequested, this, [this] {
        applyParams();
        applyAlarmConfig();
    });
    connect(m_params, &ParamPage::listDevicesRequested, this, &CrdsWorkbench::showDevices);
    connect(m_params, &ParamPage::simParamsChanged, this, [this] {
        if (crds::SimDigitizer *sim = m_engine->simDigitizer())
            sim->setSimParams(currentSimParams());  // 标定期间保持空腔覆盖
    });

    m_alarmTimer = new QTimer(this);
    m_alarmTimer->setInterval(500);
    connect(m_alarmTimer, &QTimer::timeout, this, &CrdsWorkbench::alarmTick);
    m_alarmTimer->start();

    m_params->setOpenedDigitizer(m_engine->digitizerChoice(), QString::fromStdString(openedKey(m_engine)));
    applyParams();
    applyAlarmConfig();
    updateButtons();
    updateAlarmLamp();
    appendLog(1, u("CRDS 工作台已启动，当前采集卡：%1").arg(QString::fromStdString(m_engine->engine().digitizer()->model())));
}

CrdsWorkbench::~CrdsWorkbench()
{
    m_alarmTimer->stop();
    m_engine->stop();
    m_engine->engine().stopRecording();
    m_params->saveSettings();
}

void CrdsWorkbench::applyParams()
{
    crds::ProcParams p = m_params->procParams();
    crds::SimDigitizer *sim = m_engine->simDigitizer();
    if (sim) {
        const crds::SimParams sp = currentSimParams();  // 标定期间保持空腔覆盖
        sim->setSimParams(sp);
        // 仿真卡：τ0 用本次在仿真卡上标定的值，没有则用仿真腔理论值，开箱即可看到浓度。
        // 只下发给引擎、不写入参数页：参数页的 τ0 只保存真实空腔的标定值，
        // 否则换成真卡后仿真值会被当成已标定的 τ0 使用（PR #30 审查 P1）
        p.phys.tau0_us = m_simTau0us > 0.0 ? m_simTau0us : crds::tau0Seconds(sp) * 1e6;
        if (std::fabs(p.phys.tau0_us - m_loggedSimTau0us) > 1e-9) {
            m_loggedSimTau0us = p.phys.tau0_us;
            appendLog(1, (m_simTau0us > 0.0 ? u("仿真卡：τ0 用本次空腔标定值 %1 µs（不写入参数页）")
                                             : u("仿真卡：τ0 取仿真腔理论值 %1 µs（不写入参数页，可点“空腔标定”实测）"))
                             .arg(p.phys.tau0_us, 0, 'f', 3));
        }
    } else if (!crds::tau0AppliesTo(p.phys.tau0_us, m_params->tau0CalibrationKey().toStdString(),
                                    openedKey(m_engine))) {
        // 真卡：参数页的 τ0 不是在当前实际打开的采集卡上标定的（例如另一张 NI 卡的值），不下发（PR #30 审查 P2）
        p.phys.tau0_us = 0.0;
    }
    m_engine->engine().setParams(p);
    if (m_engine->running())
        appendLog(1, u("参数已应用（采集参数需停止后重新开始才生效）"));
}

bool CrdsWorkbench::ensureDigitizer()
{
    if (m_engine->running())
        return true;  // 采集中不切换（自检、开始按钮此时本来就禁用）
    const crds::DigitizerChoice choice = m_params->digitizerChoice();
    if (crds::sameDigitizerChoice(choice, m_engine->digitizerChoice()))
        return true;
    QString err;
    if (!m_engine->setDigitizer(choice, &err)) {
        const QString cur = QString::fromStdString(m_engine->engine().digitizer()->model());
        appendLog(3, u("切换采集卡失败：%1").arg(err));
        QApplication::beep();
        QMessageBox::warning(this, u("无法切换采集卡"), u("%1\n\n当前仍使用：%2").arg(err, cur));
        return false;
    }
    appendLog(1, u("已切换采集卡：%1").arg(QString::fromStdString(m_engine->engine().digitizer()->model())));
    const std::string curKey = openedKey(m_engine);
    m_params->setOpenedDigitizer(m_engine->digitizerChoice(), QString::fromStdString(curKey));
    // 引擎换卡时已清除 τ0；上一张卡（含仿真卡）的标定值不能用于新卡
    m_simTau0us = 0.0;
    m_loggedSimTau0us = 0.0;
    if (!m_engine->simDigitizer()) {
        // 参数页的 τ0 只用于标定它的那张实际采集卡：另一张 NI 卡的标定值（包括序列号留空、
        // 但实际接的卡已经换了）、仿真卡上的值、旧版本保存的来源不明的值（可能是仿真理论值）都清零
        // （PR #30 审查 P1 / 第 2、3 轮 P2）
        const double tau0 = m_params->procParams().phys.tau0_us;
        const QString savedKey = m_params->tau0CalibrationKey();
        if (tau0 > 0.0 && !crds::tau0AppliesTo(tau0, savedKey.toStdString(), curKey)) {
            m_params->setTau0us(0.0, QString());
            if (curKey.empty())
                appendLog(2, u("读不到当前采集卡的序列号，无法确认参数页 τ0 = %1 µs 是否在这张卡上标定，已清零")
                                 .arg(tau0, 0, 'f', 3));
            else if (savedKey.isEmpty())
                appendLog(2, u("参数页 τ0 = %1 µs 没有记录是在哪张采集卡上标定的（旧版本保存，可能是仿真理论值），"
                               "不能用于当前采集卡，已清零")
                                 .arg(tau0, 0, 'f', 3));
            else
                appendLog(2, u("参数页 τ0 = %1 µs 是在另一张采集卡（%2）上标定的，不能用于当前采集卡（%3），已清零")
                                 .arg(tau0, 0, 'f', 3)
                                 .arg(savedKey, QString::fromStdString(curKey)));
        }
        if (m_params->procParams().phys.tau0_us <= 0.0)
            appendLog(2, u("当前采集卡尚未做空腔标定（τ0 = 0）：吸收系数、损耗和浓度不计算。请在空腔状态下开始采集后点“空腔标定”"));
    }
    applyParams();  // 换成仿真卡时要重新下发仿真参数；换成真卡时下发属于这张卡的 τ0
    return true;
}

void CrdsWorkbench::showDevices()
{
    QString err;
    const auto devs = m_engine->listDaqmxDevices(m_params->digitizerChoice(), &err);
    if (!err.isEmpty()) {
        QMessageBox::warning(this, u("查找 NI 设备"), err);
        return;
    }
    if (devs.empty()) {
        QMessageBox::information(this, u("查找 NI 设备"), u("NI-DAQmx 驱动已加载，但未找到任何设备"));
        return;
    }
    QStringList lines;
    for (const auto &d : devs)
        lines << u("%1    %2    S/N 0x%3")
                     .arg(QString::fromStdString(d.name), QString::fromStdString(d.product),
                          QString::number(d.serial, 16).toUpper());
    appendLog(1, u("NI-DAQmx 设备：%1").arg(lines.join(u("；"))));
    QMessageBox::information(this, u("查找 NI 设备"),
                             lines.join(QLatin1Char('\n')) + u("\n\n把要用的序列号（含 0x）填到“序列号”一栏"));
}

bool CrdsWorkbench::runSelfTest(bool quietIfOk)
{
    if (!ensureDigitizer())
        return false;
    const auto items = m_engine->engine().selfTest(m_params->acqConfig());
    bool allOk = true;
    QStringList lines;
    for (const crds::SelfTestItem &it : items) {
        allOk = allOk && it.pass;
        lines << u("%1  %2：%3")
                     .arg(it.pass ? u("✔") : u("✘"), QString::fromStdString(it.name), QString::fromStdString(it.detail));
        appendLog(it.pass ? 1 : 3, u("自检 %1：%2").arg(QString::fromStdString(it.name), QString::fromStdString(it.detail)));
    }
    if (!allOk) {
        QApplication::beep();
        QMessageBox::warning(this, u("硬件自检未通过"), lines.join(QLatin1Char('\n')));
    } else if (!quietIfOk) {
        QMessageBox::information(this, u("硬件自检通过"), lines.join(QLatin1Char('\n')));
    }
    return allOk;
}

void CrdsWorkbench::startAcq()
{
    if (!ensureDigitizer())
        return;
    applyParams();
    if (!runSelfTest(true))
        return;
    QString err;
    if (!m_engine->start(m_params->acqConfig(), &err)) {
        QApplication::beep();
        QMessageBox::warning(this, u("无法开始采集"), err);
        return;
    }
    m_analysis->clearSeries();
    updateButtons();
}

void CrdsWorkbench::stopAcq()
{
    abortCalibration();
    // 先停采集：处理线程会把队列里剩下的数据处理完、写出最后一组统计
    m_engine->stop();
    // 再关录制文件，保证文件内容和界面统计一致
    if (m_aRecord->isChecked())
        m_aRecord->setChecked(false);
    updateButtons();
}

crds::SimParams CrdsWorkbench::currentSimParams() const
{
    crds::SimParams sp = m_params->simParams();
    if (m_calibrating) {
        // 仿真空腔：浓度、漂移、随机游走置 0，关闭扫描。
        // 标定期间任何参数提交都走这里，避免把样品浓度重新写回仿真卡污染标定
        sp.concentration_ppm = 0.0;
        sp.concDriftAmp_ppm = 0.0;
        sp.concWalk_ppm = 0.0;
        sp.scan = false;
    }
    return sp;
}

void CrdsWorkbench::abortCalibration()
{
    if (!m_calibrating)
        return;
    m_calibrating = false;
    m_engine->engine().cancelCalibration();
    if (crds::SimDigitizer *sim = m_engine->simDigitizer())
        sim->setSimParams(m_params->simParams());  // 恢复仿真浓度
    appendLog(2, u("空腔标定已中止"));
}

void CrdsWorkbench::toggleRecording(bool on)
{
    if (on) {
        // 先换到参数页选的采集卡，录制文件里记下的才是实际采集数据的卡；
        // 录制开始后换卡会被拒绝（PR #30 审查 P2）
        if (!ensureDigitizer()) {
            const QSignalBlocker b(m_aRecord);
            m_aRecord->setChecked(false);
            updateButtons();
            return;
        }
        std::string err;
        if (!m_engine->engine().startRecording(m_params->dataRoot().toStdString(), m_params->sampleId().toStdString(),
                                               &err, m_params->recordingOptions())) {
            QMessageBox::warning(this, u("无法开始录制"), QString::fromStdString(err));
            const QSignalBlocker b(m_aRecord);
            m_aRecord->setChecked(false);
        }
    } else {
        m_engine->engine().stopRecording();
    }
    updateButtons();
}

void CrdsWorkbench::calibrate()
{
    if (!m_engine->running()) {
        QMessageBox::information(this, u("空腔标定"), u("请先开始采集，并确认腔内为空腔（无吸收样品）。"));
        return;
    }
    uint64_t minVersion = 0;
    if (crds::SimDigitizer *sim = m_engine->simDigitizer()) {
        // 仿真：临时把浓度设为 0、关闭扫描，模拟空腔。
        // 只统计这个参数版本之后生成的波形，队列里积压的旧数据和跨版本的平均都不会计入
        m_calibrating = true;  // 先置位，currentSimParams() 返回空腔覆盖后的参数
        minVersion = sim->setSimParams(currentSimParams());
        appendLog(1, u("仿真：标定期间浓度临时设为 0"));
    }
    m_calibrating = true;
    m_engine->engine().calibrateEmptyCavity(50, minVersion);
    appendLog(1, u("开始空腔标定：取空腔数据的 50 次有效拟合平均 τ"));
    updateButtons();
}

void CrdsWorkbench::onStats(const crds::EngineStats &s)
{
    // 接收计数在增长 = 采集卡还在送数据（与处理、拟合是否成功无关）
    m_alarms.onReceivedCount(s.received, crds::nowMs());
    m_analysis->showStats(s);
    QString rec;
    if (m_aRecord->isChecked()) {
        rec = u(" | ● 录制中");
        if (s.rawTdmsActive || s.rawTdmsRecords > 0)
            rec += u("（TDMS %1 条 %2 MB%3）")
                       .arg(s.rawTdmsRecords)
                       .arg(static_cast<double>(s.rawTdmsBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                       .arg(s.rawTdmsActive ? QString() : u("，已停写"));
    }
    m_status->setText(u("接收 %1 | 丢弃 %2 | 拟合 %3（有效 %4）| %5 次/秒 | 队列 %6%7")
                          .arg(s.received)
                          .arg(s.dropped)
                          .arg(s.fitted)
                          .arg(s.valid)
                          .arg(s.fitsPerSecond, 0, 'f', 1)
                          .arg(s.queueDepth)
                          .arg(rec));
    if (m_calibrating && !m_engine->engine().calibrating()) {
        m_calibrating = false;
        const double tau0 = m_engine->engine().stats().tau0_us;  // 重新读取，s 可能是标定完成前的快照
        if (crds::SimDigitizer *sim = m_engine->simDigitizer()) {
            // 仿真卡的标定值只在本次运行的仿真卡上使用，不写入参数页（参数页只存真实空腔的 τ0）
            m_simTau0us = tau0;
            m_loggedSimTau0us = tau0;
            sim->setSimParams(m_params->simParams());  // 恢复仿真浓度
            showCalibrationDone(u("τ0 = %1 µs（仿真卡，仅本次运行使用，不写入参数页）").arg(tau0, 0, 'f', 4));
        } else {
            // 记下标定所用的实际采集卡（按驱动读回的序列号），换到别的卡时不会沿用（PR #30 审查 P2）
            const QString key = QString::fromStdString(openedKey(m_engine));
            m_params->setTau0us(tau0, key);
            if (key.isEmpty())
                appendLog(2, u("读不到当前采集卡的序列号：本次标定值只在本次运行使用，下次“应用参数”或换卡后不会沿用"));
            showCalibrationDone(u("τ0 = %1 µs，已写入参数页（只用于当前采集卡 %2）")
                                    .arg(tau0, 0, 'f', 4)
                                    .arg(key.isEmpty() ? u("（序列号未知）") : key));
        }
        updateButtons();
    }
    if (!m_engine->running() && m_aStop->isEnabled())
        updateButtons();  // 掉线等原因停止
}

void CrdsWorkbench::showCalibrationDone(const QString &text)
{
    // 这里在 CrdsEngineQt::drain() 发出的 statsUpdated 里执行，不能用模态框（QMessageBox::information）：
    // 对话框不关，drain() 就不返回，后续接收计数、拟合结果都送不到报警判定，而 500 ms 报警定时器
    // 仍在对话框的事件循环里运行，停留超过无数据超时就会误报采集中断（PR #73 审查 P2）。
    // 所以用非模态框，同时写一条日志
    appendLog(1, u("空腔标定完成：%1").arg(text));
    QMessageBox *box = m_calibBox.data();
    if (!box) {
        box = new QMessageBox(QMessageBox::Information, u("空腔标定完成"), text, QMessageBox::Ok, this);
        m_calibBox = box;
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setModal(false);
    } else {
        box->setText(text);  // 上一次的提示还开着：换成最新结果，不叠窗口
    }
    box->show();
    box->raise();
}

void CrdsWorkbench::onFault(int code, const QString &msg)
{
    const auto fc = static_cast<crds::FaultCode>(code);
    const QString title = QString::fromUtf8(crds::faultName(fc));
    appendLog(fc == crds::FaultCode::LowSnr ? 2 : 3, QStringLiteral("[%1] %2").arg(title, msg));

    // 掉线 / 触发丢失 / 断路 → 采集中断报警（声光 + 弹窗由报警负责）
    m_alarms.onFault(fc, msg.toStdString(), crds::nowMs());
    processAlarmEvents();

    if (fc == crds::FaultCode::DeviceLost) {
        // 规格书 3.10-4：掉线自动暂停，已采数据处理完并落盘
        abortCalibration();
        m_engine->stop();
        updateButtons();
    }

    // 报警已经负责提示的故障不再单独弹窗，避免同一件事弹两个窗口
    if (m_alarms.coversFault(fc))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastPopupMs.value(code, 0) < 5000)
        return;
    m_lastPopupMs.insert(code, now);
    QApplication::beep();  // 声 + 弹窗报警（规格书 3.11-3）
    auto *box = new QMessageBox(fc == crds::FaultCode::LowSnr ? QMessageBox::Information : QMessageBox::Warning, title, msg,
                                QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setModal(false);
    box->show();
}

void CrdsWorkbench::appendLog(int level, const QString &text)
{
    level = qBound(0, level, 3);
    const QString line = QStringLiteral("%1  %2  %3")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")),
                                  QString::fromLatin1(kLevelName[level]).leftJustified(5), text);
    m_log->appendPlainText(line);
    emit logMessage(level, text);
}

void CrdsWorkbench::updateButtons()
{
    const bool run = m_engine->running();
    m_aStart->setEnabled(!run);
    m_aStop->setEnabled(run);
    m_aSelfTest->setEnabled(!run);
    m_aCalib->setEnabled(run && !m_calibrating);
    syncAlarmRunning();
}

// ---------------------------------------------------------------- 报警

void CrdsWorkbench::applyAlarmConfig()
{
    std::string err;
    if (!m_alarms.setConfig(m_params->alarmConfig(), m_params->alarmConcSource(), crds::nowMs(), &err)) {
        const QString e = QString::fromStdString(err);
        appendLog(3, u("报警设置无效，仍使用原来的报警设置：%1").arg(e));
        QMessageBox::warning(this, u("报警设置无效"), u("%1\n\n仍使用原来的报警设置，请在参数页“报警”一组修改后重新应用。").arg(e));
        return;
    }
    processAlarmEvents();  // 关闭某一类报警时，该类报警立即恢复
    updateAlarmLamp();
}

bool CrdsWorkbench::concAvailable() const
{
    // τ0 未标定时引擎给出的浓度是 0；空腔标定期间腔内没有样品（仿真卡浓度临时置 0），都不判浓度
    return !m_calibrating && m_engine->engine().stats().tau0_us > 0.0;
}

void CrdsWorkbench::onRowsForAlarm(const QVector<crds::FitRow> &rows)
{
    const bool avail = concAvailable();
    const int64_t now = crds::nowMs();
    for (const crds::FitRow &r : rows) {
        crds::alarm::FitSample s;
        s.valid = r.valid;
        s.snr = r.snr;
        s.fixedWavelength = r.scanIndex < 0;
        s.conc_ppm = r.conc_ppm;
        s.concKalman_ppm = r.concKalman_ppm;
        m_alarms.onFit(s, avail, now);
    }
    processAlarmEvents();
}

void CrdsWorkbench::syncAlarmRunning()
{
    const bool run = m_engine->running();
    if (m_alarms.running() != run)
        m_alarms.setRunning(run, crds::nowMs());
}

void CrdsWorkbench::alarmTick()
{
    syncAlarmRunning();  // 掉线等原因停止时也及时告诉报警判定（停止后不做超时判定）
    m_alarms.tick(crds::nowMs());
    processAlarmEvents();
    ++m_alarmPhase;
    updateAlarmLamp();
    if (m_alarms.monitor().soundOn() && m_alarmPhase % 2 == 0)
        QApplication::beep();  // 未确认的报警每秒响一次，直到“确认报警”
}

void CrdsWorkbench::processAlarmEvents()
{
    const std::vector<crds::alarm::Event> events = m_alarms.takeEvents();
    if (events.empty())
        return;
    for (const crds::alarm::Event &e : events) {
        const QString msg = QString::fromStdString(e.message);
        appendLog(e.raised ? 3 : 1, (e.raised ? u("[报警] ") : u("[报警恢复] ")) + msg);
        if (e.raised) {
            QApplication::beep();
            showAlarmPopup(e.kind, msg);
        } else if (QMessageBox *box = m_alarmBoxes[static_cast<size_t>(e.kind)].data()) {
            // 弹窗还开着：补一行恢复信息，操作员能看到报警已经过去
            box->setText(box->text() + u("\n%1  %2").arg(nowText(), msg));
        }
    }
    updateAlarmLamp();
}

void CrdsWorkbench::showAlarmPopup(crds::alarm::Kind kind, const QString &text)
{
    QPointer<QMessageBox> &slot = m_alarmBoxes[static_cast<size_t>(kind)];
    const QString line = u("%1  %2").arg(nowText(), text);
    QMessageBox *box = slot.data();
    if (!box) {
        box = new QMessageBox(QMessageBox::Critical, u("报警：%1").arg(QString::fromUtf8(crds::alarm::kindName(kind))),
                              line, QMessageBox::Ok, this);
        slot = box;
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setModal(false);
        if (QAbstractButton *ok = box->button(QMessageBox::Ok))
            ok->setText(u("确认"));
        // 关掉弹窗 = 确认这一类报警（消音），报警条件仍在时报警灯保持红色
        connect(box, &QMessageBox::finished, this, [this, kind] {
            m_alarms.monitor().acknowledge(kind);
            updateAlarmLamp();
        });
    } else {
        box->setText(line);  // 同一类再次报警：换成最新的内容
    }
    box->show();
    box->raise();
    box->activateWindow();
}

void CrdsWorkbench::acknowledgeAlarms()
{
    if (!m_alarms.monitor().soundOn())
        return;
    m_alarms.monitor().acknowledgeAll();
    appendLog(1, u("报警已确认（消音）：%1").arg(QString::fromStdString(m_alarms.statusText())));
    updateAlarmLamp();
}

void CrdsWorkbench::resetAlarms()
{
    m_alarms.monitor().reset(crds::nowMs());
    processAlarmEvents();  // 每类正在报警的写一条“已手动复位”
    updateAlarmLamp();
}

void CrdsWorkbench::updateAlarmLamp()
{
    const crds::alarm::Monitor &m = m_alarms.monitor();
    m_alarmLamp->setText(u("● %1").arg(QString::fromStdString(m_alarms.statusText())));
    QString style;
    if (!m.anyActive())
        style = QStringLiteral("color:#2e7d32;padding:2px 6px;");
    else if (m.soundOn() && m_alarmPhase % 2 == 0)
        style = QStringLiteral("color:white;background:#c62828;font-weight:bold;padding:2px 6px;");
    else
        style = QStringLiteral("color:#c62828;font-weight:bold;padding:2px 6px;");
    m_alarmLamp->setStyleSheet(style);
    m_aAlarmAck->setEnabled(m.soundOn());
    m_aAlarmReset->setEnabled(m.anyActive());
}
