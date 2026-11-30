#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QVector>

// 一帧采样数据（与具体协议无关，协议层负责把报文解析成它）
struct DataFrame {
    quint32 deviceTimeMs = 0;   // 设备时间戳（毫秒，允许回绕）
    qint64 hostTimeMs = 0;      // 上位机收到的时间（epoch 毫秒）
    QVector<float> values;      // 各通道数值，下标即通道号
};

enum class LogLevel : int { Debug = 0, Info = 1, Warn = 2, Error = 3 };

struct LogEntry {
    qint64 timeMs = 0;          // epoch 毫秒
    LogLevel level = LogLevel::Info;
    QString source;             // "设备" / "上位机"
    QString text;
};

Q_DECLARE_METATYPE(DataFrame)
Q_DECLARE_METATYPE(LogEntry)

inline QString levelName(LogLevel l)
{
    switch (l) {
    case LogLevel::Debug: return QStringLiteral("DEBUG");
    case LogLevel::Info:  return QStringLiteral("INFO");
    case LogLevel::Warn:  return QStringLiteral("WARN");
    case LogLevel::Error: return QStringLiteral("ERROR");
    }
    return QStringLiteral("?");
}

inline QString formatTime(qint64 epochMs)
{
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

inline QString sourceDevice() { return QString::fromUtf8("设备"); }
inline QString sourceHost()   { return QString::fromUtf8("上位机"); }
