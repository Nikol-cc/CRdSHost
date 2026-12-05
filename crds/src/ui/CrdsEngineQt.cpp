#include "CrdsEngineQt.h"

#include "engine/EventOrder.h"

CrdsEngineQt::CrdsEngineQt(QObject *parent) : QObject(parent)
{
    // 启动时默认仿真卡；参数页选了 NI 卡时，工作台在自检 / 开始采集前再切换
    auto sim = std::make_unique<crds::SimDigitizer>();
    m_sim = sim.get();
    m_engine.setDigitizer(std::move(sim));

    crds::CrdsEngine::Callbacks cb;
    cb.frame = [this](std::shared_ptr<const crds::DisplayFrame> f) {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_frame = std::move(f);  // 只保留最新一帧
    };
    cb.row = [this](const crds::FitRow &r) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_rows.size() < 100000)  // 界面卡住时也不会无限增长
            m_rows.push_back(r);
    };
    cb.group = [this](const crds::GroupRow &g) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_groups.size() < 10000)
            m_groups.push_back(g);
    };
    cb.spectrum = [this](const std::vector<crds::GroupRow> &pts, double c, double ck) {
        Spectrum s;
        s.points = QVector<crds::GroupRow>(pts.begin(), pts.end());
        s.conc = c;
        s.concK = ck;
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_spectra.size() < 100)
            m_spectra.push_back(s);
    };
    cb.fault = [this](crds::FaultCode c, const std::string &msg) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_faults.size() < 1000)
            m_faults.push_back({static_cast<int>(c), QString::fromStdString(msg), static_cast<int>(m_rows.size())});
    };
    cb.log = [this](int level, const std::string &msg) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_logs.size() < 1000)
            m_logs.push_back({level, QString::fromStdString(msg)});
    };
    m_engine.setCallbacks(cb);

    m_timer.setInterval(33);
    connect(&m_timer, &QTimer::timeout, this, &CrdsEngineQt::drain);
    m_timer.start();
}

CrdsEngineQt::~CrdsEngineQt()
{
    m_timer.stop();
    m_engine.stop();
    m_engine.stopRecording();
}

bool CrdsEngineQt::setDigitizer(const crds::DigitizerChoice &choice, QString *err)
{
    if (m_engine.running()) {
        if (err)
            *err = QString::fromUtf8("采集中不能更换采集卡，请先停止");
        return false;
    }
    if (m_engine.digitizer() && crds::sameDigitizerChoice(choice, m_choice))
        return true;
    if (m_engine.recording()) {
        // 录制文件里记的是开始录制时的采集卡，换卡后继续写会让数据来源对不上
        if (err)
            *err = QString::fromUtf8("录制中不能更换采集卡，请先停止录制");
        return false;
    }
    std::string e;
    std::unique_ptr<crds::IDigitizer> d = m_factory.create(choice, &e);
    if (!d) {
        if (err)
            *err = QString::fromStdString(e);
        return false;
    }
    crds::IDigitizer *raw = d.get();
    if (!m_engine.setDigitizer(std::move(d), &e)) {  // 成功时旧采集卡在这里停止并析构
        if (err)
            *err = QString::fromStdString(e);
        return false;
    }
    m_sim = choice.kind == crds::DigitizerKind::Sim ? static_cast<crds::SimDigitizer *>(raw) : nullptr;
    m_choice = choice;
    return true;
}

std::vector<crds::DaqmxDigitizer::DeviceInfo> CrdsEngineQt::listDaqmxDevices(const crds::DigitizerChoice &choice,
                                                                             QString *err)
{
    std::string e;
    auto devs = m_factory.listDaqmxDevices(choice.daqmxLibrary, &e);
    if (!e.empty() && err)
        *err = QString::fromStdString(e);
    return devs;
}

bool CrdsEngineQt::start(const crds::AcqConfig &cfg, QString *err)
{
    std::string e;
    const bool ok = m_engine.start(cfg, &e);
    if (!ok && err)
        *err = QString::fromStdString(e);
    drain();  // 启动失败时的告警马上送出去
    return ok;
}

void CrdsEngineQt::stop()
{
    m_engine.stop();
    drain();
}

void CrdsEngineQt::drain()
{
    // 接收方处理信号时可能调 stop()（例如掉线自动停止），stop() 又会调 drain()：
    // 嵌套取数会让新数据比本批剩下的旧数据先发出去。这里直接返回，剩下的由下一次定时器取走
    if (m_draining)
        return;
    m_draining = true;

    std::shared_ptr<const crds::DisplayFrame> frame;
    QVector<crds::FitRow> rows;
    QVector<crds::GroupRow> groups;
    QVector<Spectrum> spectra;
    QVector<PendingFault> faults;
    QVector<QPair<int, QString>> logs;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        frame.swap(m_frame);
        rows.swap(m_rows);
        groups.swap(m_groups);
        spectra.swap(m_spectra);
        faults.swap(m_faults);
        logs.swap(m_logs);
    }
    for (const auto &l : std::as_const(logs))
        emit logMessage(l.first, l.second);
    // 故障和拟合结果按产生顺序交错发送：断路前的旧拟合先到，断路后的新拟合后到，
    // 报警判定才不会拿断路之前的拟合当作“信号已恢复”（docs/alarm-backup.md 5.1）
    const size_t rowCount = static_cast<size_t>(rows.size());
    crds::emitInOrder(
        rowCount, static_cast<size_t>(faults.size()),
        [&faults](size_t i) {
            const int n = faults.at(static_cast<int>(i)).rowsBefore;
            return n > 0 ? static_cast<size_t>(n) : size_t(0);
        },
        [this, &rows, rowCount](size_t begin, size_t end) {
            if (begin == 0 && end == rowCount)
                emit rowsReady(rows);
            else
                emit rowsReady(rows.mid(static_cast<int>(begin), static_cast<int>(end - begin)));
        },
        [this, &faults](size_t i) {
            const PendingFault &f = faults.at(static_cast<int>(i));
            emit faultRaised(f.code, f.message);
        });
    if (frame)
        emit frameReady(frame);
    for (const auto &g : std::as_const(groups))
        emit groupReady(g);
    for (const auto &s : std::as_const(spectra))
        emit spectrumReady(s.points, s.conc, s.concK);
    if (++m_statsTick >= 15) {  // 约 0.5 秒更新一次状态
        m_statsTick = 0;
        emit statsUpdated(m_engine.stats());
    }
    m_draining = false;
}
