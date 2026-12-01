#pragma once

#include <QHostAddress>
#include <QObject>
#include <atomic>

#include "core/Types.h"

class IProtocol;
class QTcpSocket;
class QUdpSocket;
class QTimer;

// 通信层：跑在独立线程里，负责 TCP/UDP 收发、断线重连、心跳。
// 收到的字节直接交给协议层解析，协议层的信号由界面线程接收（自动走队列连接）。
// 界面线程调用 openLink/closeLink/send 时必须用 QMetaObject::invokeMethod 排队调用。
class DeviceLink : public QObject {
    Q_OBJECT
public:
    enum Mode { TcpClient = 0, Udp = 1 };

    // 接管 protocol 的所有权（设为子对象，随本对象一起移到工作线程）
    explicit DeviceLink(IProtocol *protocol, QObject *parent = nullptr);

    IProtocol *protocol() const { return m_protocol; }

    // 线程安全：控制是否把原始收发字节发给界面（高速数据时可关掉省开销）
    void setRawEchoEnabled(bool on) { m_rawEcho.store(on); }

public slots:
    void openLink(int mode, const QString &host, quint16 remotePort, quint16 localPort);
    void closeLink();
    void send(const QByteArray &data);

signals:
    void connectionChanged(bool connected, const QString &description);
    // 打开失败且不会再重试（UDP 地址无效、绑定失败）。TCP 自动重连期间不发。
    // attempt 是第几次 openLink（从 1 开始），调用方据此忽略过期的通知。
    void linkClosed(quint64 attempt, const QString &reason);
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

private:
    void handleIncoming(const QByteArray &data);
    void writeRaw(const QByteArray &data, bool echo);
    void scheduleReconnect();
    void cleanup();
    void setState(bool connected, const QString &desc);
    void log(LogLevel level, const QString &text);

    IProtocol *m_protocol;
    QTcpSocket *m_tcp = nullptr;
    QUdpSocket *m_udp = nullptr;
    QTimer *m_reconnectTimer;
    QTimer *m_connectTimeout;
    QTimer *m_heartbeatTimer;

    int m_mode = TcpClient;
    QString m_host;
    QHostAddress m_udpPeer;
    quint16 m_remotePort = 0;
    quint16 m_localPort = 0;
    bool m_wantOpen = false;
    bool m_connected = false;
    quint64 m_openAttempt = 0;   // openLink 调用次数
    QString m_lastError;
    std::atomic_bool m_rawEcho{true};
};
