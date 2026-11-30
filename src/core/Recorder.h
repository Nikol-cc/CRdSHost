#pragma once

#include <QByteArray>
#include <QFile>
#include <QObject>
#include <QTimer>

#include "core/Types.h"

// 录制：把解析后的数据写成 CSV、日志写成 TXT。带写缓冲，每秒刷盘一次。
class Recorder : public QObject {
    Q_OBJECT
public:
    explicit Recorder(QObject *parent = nullptr);
    ~Recorder() override;

    bool start(const QString &dir, QString *error);
    void stop();
    bool isRecording() const { return m_recording; }
    QString dataPath() const { return m_data.fileName(); }
    QString logPath() const { return m_log.fileName(); }
    qint64 bytesWritten() const { return m_bytesWritten; }

    void writeData(const DataFrame &f);
    void writeLog(const LogEntry &e);

    static QString formatLogLine(const LogEntry &e);

private:
    void flush();

    QFile m_data;
    QFile m_log;
    QByteArray m_dataBuf;
    QByteArray m_logBuf;
    QTimer m_flushTimer;
    bool m_recording = false;
    int m_dataChannels = -1;
    qint64 m_bytesWritten = 0;
};
