#pragma once

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <atomic>

#include "core/Types.h"

class IProtocol;
class QTcpSocket;
class QUdpSocket;
class QTimer;

// 通信层：跑在独立线程里，负责 TCP/UDP 收发、断线重连、心跳、设备无响应检测。
// 收到的字节直接交给协议层解析，协议层的信号由界面线程接收（自动走队列连接）。
// 界面线程调用 openLink/closeLink/send 时必须用 QMetaObject::invokeMethod 排队调用。
class DeviceLink : public QObject {
    Q_OBJECT
public:
    enum Mode { TcpClient = 0, Udp = 1 };

    // 连接后超过这么久没有收到任何合法帧（心跳帧也算）即视为设备无响应
    static constexpr int kDefaultStallTimeoutMs = 5000;
    // TCP 下无响应持续到超时的这个倍数时主动断开并重连
    static constexpr int kStallReconnectFactor = 3;

    // 接管 protocol 的所有权（设为子对象，随本对象一起移到工作线程）
    explicit DeviceLink(IProtocol *protocol, QObject *parent = nullptr);

    IProtocol *protocol() const { return m_protocol; }

    // 线程安全：控制是否把原始收发字节发给界面（高速数据时可关掉省开销）
    void setRawEchoEnabled(bool on) { m_rawEcho.store(on); }

    // 线程安全：无响应超时（毫秒，最小 50），下一次建立连接时生效。主要供测试缩短等待时间
    void setStallTimeoutMs(int ms) { m_stallTimeoutMs.store(ms < 50 ? 50 : ms); }

public slots:
    void openLink(int mode, const QString &host, quint16 remotePort, quint16 localPort);
    void closeLink();
    void send(const QByteArray &data);

signals:
    void connectionChanged(bool connected, const QString &description);
    // 打开失败且不会再重试（UDP 地址无效、绑定失败）。TCP 自动重连期间不发。
    // attempt 是第几次 openLink（从 1 开始），调用方据此忽略过期的通知。
    void linkClosed(quint64 attempt, const QString &reason);
    // 设备无响应状态变化：true = 连接后超时未收到合法帧；false = 恢复收到合法帧，或用户断开/重新打开。
    // 同一次无响应期间（包括其间 TCP 的自动重连）只发一次 true。
    void dataStall(bool stalled);
    void rawData(const QByteArray &data, bool incoming);
    void rxBytes(qint64 n);
    void localLog(const LogEntry &entry);

private slots:
    void tryConnectTcp();
    void onTcpConnected();
    void onTcpDisconnected();
    void onTcpReadyRead();
    void onUdpReadyRead();
    void sendHeartbeat();
    void onFrameReceived();
    void checkStall();

private:
    void handleIncoming(const QByteArray &data);
    void writeRaw(const QByteArray &data, bool echo);
    void scheduleReconnect();
    void cleanup();
    void clearStall();
    void setState(bool connected, const QString &desc);
    void log(LogLevel level, const QString &text);

    IProtocol *m_protocol;
    QTcpSocket *m_tcp = nullptr;
    QUdpSocket *m_udp = nullptr;
    QTimer *m_reconnectTimer;
    QTimer *m_connectTimeout;
    QTimer *m_heartbeatTimer;
    QTimer *m_stallTimer;          // 只在已连接时运行，周期检查距上一合法帧的时间

    int m_mode = TcpClient;
    QString m_host;
    QHostAddress m_udpPeer;
    quint16 m_remotePort = 0;
    quint16 m_localPort = 0;
    bool m_wantOpen = false;
    bool m_connected = false;
    bool m_stalled = false;        // 当前处于无响应期（已告警）
    int m_activeStallMs = kDefaultStallTimeoutMs;   // 本次连接使用的超时
    QElapsedTimer m_lastFrame;     // 本次连接内最后一个合法帧（或连接建立）的时刻
    quint64 m_openAttempt = 0;     // openLink 调用次数
    QString m_lastError;
    std::atomic_bool m_rawEcho{true};
    std::atomic_int m_stallTimeoutMs{kDefaultStallTimeoutMs};
};
