#include "core/Recorder.h"

#include <QDir>

namespace {
constexpr int kFlushThreshold = 256 * 1024;
const char kUtf8Bom[] = "\xEF\xBB\xBF";   // 让 Excel 正确识别中文
}

Recorder::Recorder(QObject *parent) : QObject(parent)
{
    m_flushTimer.setInterval(1000);
    connect(&m_flushTimer, &QTimer::timeout, this, &Recorder::flush);
}

Recorder::~Recorder()
{
    stop();
}

bool Recorder::start(const QString &dir, QString *error)
{
    stop();
    if (!QDir().mkpath(dir)) {
        if (error) *error = QString::fromUtf8("无法创建目录 %1").arg(dir);
        return false;
    }
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    m_data.setFileName(QDir(dir).filePath(QStringLiteral("data_%1.csv").arg(stamp)));
    m_log.setFileName(QDir(dir).filePath(QStringLiteral("log_%1.txt").arg(stamp)));

    if (!m_data.open(QIODevice::WriteOnly)) {
        if (error) *error = m_data.errorString();
        return false;
    }
    if (!m_log.open(QIODevice::WriteOnly)) {
        if (error) *error = m_log.errorString();
        m_data.close();
        return false;
    }
    m_data.write(kUtf8Bom, 3);
    m_log.write(kUtf8Bom, 3);
    m_dataChannels = -1;
    m_bytesWritten = 0;
    m_recording = true;
    m_flushTimer.start();
    return true;
}

void Recorder::stop()
{
    if (!m_recording)
        return;
    flush();
    m_flushTimer.stop();
    m_data.close();
    m_log.close();
    m_recording = false;
}

void Recorder::writeData(const DataFrame &f)
{
    if (!m_recording)
        return;
    if (f.values.size() != m_dataChannels) {
        // 首帧或通道数变化时写表头
        m_dataChannels = f.values.size();
        QByteArray header = "host_time,device_time_ms";
        for (int i = 0; i < m_dataChannels; ++i)
            header += ",ch" + QByteArray::number(i);
        m_dataBuf += header + '\n';
    }
    QByteArray line = formatTime(f.hostTimeMs).toUtf8();
    line += ',';
    line += QByteArray::number(f.deviceTimeMs);
    for (float v : f.values) {
        line += ',';
        line += QByteArray::number(double(v), 'g', 7);
    }
    line += '\n';
    m_dataBuf += line;
    if (m_dataBuf.size() > kFlushThreshold)
        flush();
}

void Recorder::writeLog(const LogEntry &e)
{
    if (!m_recording)
        return;
    m_logBuf += formatLogLine(e).toUtf8();
    m_logBuf += '\n';
    if (m_logBuf.size() > kFlushThreshold)
        flush();
}

QString Recorder::formatLogLine(const LogEntry &e)
{
    return QStringLiteral("%1 [%2] [%3] %4").arg(formatTime(e.timeMs), levelName(e.level), e.source, e.text);
}

void Recorder::flush()
{
    if (!m_dataBuf.isEmpty()) {
        m_bytesWritten += m_data.write(m_dataBuf);
        m_data.flush();
        m_dataBuf.clear();
    }
    if (!m_logBuf.isEmpty()) {
        m_bytesWritten += m_log.write(m_logBuf);
        m_log.flush();
        m_logBuf.clear();
    }
}
