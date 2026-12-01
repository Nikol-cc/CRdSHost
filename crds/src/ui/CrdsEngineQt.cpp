#include "CrdsEngineQt.h"

CrdsEngineQt::CrdsEngineQt(QObject *parent) : QObject(parent)
{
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
            m_faults.push_back({static_cast<int>(c), QString::fromStdString(msg)});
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
    std::shared_ptr<const crds::DisplayFrame> frame;
    QVector<crds::FitRow> rows;
    QVector<crds::GroupRow> groups;
    QVector<Spectrum> spectra;
    QVector<QPair<int, QString>> faults, logs;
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
    for (const auto &f : std::as_const(faults))
        emit faultRaised(f.first, f.second);
    if (frame)
        emit frameReady(frame);
    if (!rows.isEmpty())
        emit rowsReady(rows);
    for (const auto &g : std::as_const(groups))
        emit groupReady(g);
    for (const auto &s : std::as_const(spectra))
        emit spectrumReady(s.points, s.conc, s.concK);
    if (++m_statsTick >= 15) {  // 约 0.5 秒更新一次状态
        m_statsTick = 0;
        emit statsUpdated(m_engine.stats());
    }
}
