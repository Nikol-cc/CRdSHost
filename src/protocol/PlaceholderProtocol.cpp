#include "protocol/PlaceholderProtocol.h"

#include <QDateTime>
#include <QtEndian>
#include <cstring>

#include "protocol/Crc16.h"

QByteArray PlaceholderProtocol::buildFrame(quint8 cmd, const QByteArray &payload)
{
    QByteArray f;
    f.reserve(kHeaderSize + payload.size() + 2);
    f.append(char(0xAA));
    f.append(char(0x55));
    f.append(char(cmd));
    const quint16 len = quint16(payload.size());
    f.append(char(len & 0xFF));
    f.append(char(len >> 8));
    f.append(payload);
    const quint16 crc = crc16Modbus(reinterpret_cast<const uchar *>(f.constData()) + 2, f.size() - 2);
    f.append(char(crc & 0xFF));
    f.append(char(crc >> 8));
    return f;
}

void PlaceholderProtocol::feed(const QByteArray &bytes)
{
    m_buf.append(bytes);
    if (m_buf.size() > kMaxBuffer) {
        m_buf.clear();
        emit frameError(QString::fromUtf8("接收缓冲区超过 %1 字节仍无完整帧，已丢弃").arg(kMaxBuffer));
        return;
    }

    static const QByteArray kHead("\xAA\x55", 2);

    for (;;) {
        const int idx = m_buf.indexOf(kHead);
        if (idx < 0) {
            // 没有帧头：只保留可能是半个帧头的最后一个 0xAA
            const bool keepLast = !m_buf.isEmpty() && quint8(m_buf.at(m_buf.size() - 1)) == 0xAA;
            m_buf = keepLast ? m_buf.right(1) : QByteArray();
            return;
        }
        if (idx > 0)
            m_buf.remove(0, idx);   // 丢弃帧头前的垃圾字节
        if (m_buf.size() < kHeaderSize)
            return;

        const auto *p = reinterpret_cast<const uchar *>(m_buf.constData());
        const quint8 cmd = p[2];
        const quint16 len = qFromLittleEndian<quint16>(p + 3);
        if (len > kMaxPayload) {
            emit frameError(QString::fromUtf8("长度字段异常: %1").arg(len));
            m_buf.remove(0, 2);     // 跳过这个假帧头继续找
            continue;
        }

        const int total = kHeaderSize + len + 2;
        if (m_buf.size() < total)
            return;                 // 半包，等后续数据

        const quint16 crcRecv = qFromLittleEndian<quint16>(p + kHeaderSize + len);
        const quint16 crcCalc = crc16Modbus(p + 2, 3 + len);
        if (crcRecv != crcCalc) {
            emit frameError(QString::fromUtf8("CRC 校验失败 cmd=0x%1 收到=%2 计算=%3")
                                .arg(uint(cmd), 2, 16, QChar('0'))
                                .arg(crcRecv, 4, 16, QChar('0'))
                                .arg(crcCalc, 4, 16, QChar('0')));
            m_buf.remove(0, 2);
            continue;
        }

        const QByteArray payload = m_buf.mid(kHeaderSize, len);
        m_buf.remove(0, total);
        handleFrame(cmd, payload);
    }
}

void PlaceholderProtocol::handleFrame(quint8 cmd, const QByteArray &payload)
{
    const auto *p = reinterpret_cast<const uchar *>(payload.constData());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    switch (cmd) {
    case CmdData: {
        if (payload.size() < 5) {
            emit frameError(QString::fromUtf8("数据帧负载过短: %1").arg(payload.size()));
            return;
        }
        const int n = p[4];
        if (payload.size() != 5 + n * 4) {
            emit frameError(QString::fromUtf8("数据帧长度与通道数不符: len=%1 n=%2").arg(payload.size()).arg(n));
            return;
        }
        DataFrame f;
        f.deviceTimeMs = qFromLittleEndian<quint32>(p);
        f.hostTimeMs = now;
        f.values.resize(n);
        for (int i = 0; i < n; ++i) {
            const quint32 raw = qFromLittleEndian<quint32>(p + 5 + i * 4);
            float v;
            std::memcpy(&v, &raw, sizeof v);
            f.values[i] = v;
        }
        emit frameReceived(cmd);
        emit dataFrame(f);
        break;
    }
    case CmdLog: {
        if (payload.isEmpty()) {
            emit frameError(QString::fromUtf8("日志帧为空"));
            return;
        }
        LogEntry e;
        e.timeMs = now;
        e.level = LogLevel(qBound(0, int(p[0]), 3));
        e.source = sourceDevice();
        e.text = QString::fromUtf8(payload.constData() + 1, payload.size() - 1);
        emit frameReceived(cmd);
        emit logEntry(e);
        break;
    }
    case CmdHeartbeat:
        emit frameReceived(cmd);
        break;
    default:
        emit frameError(QString::fromUtf8("未知命令 0x%1").arg(uint(cmd), 2, 16, QChar('0')));
        break;
    }
}
