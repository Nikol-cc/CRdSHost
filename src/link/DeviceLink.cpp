#include "link/DeviceLink.h"

#include <QDateTime>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include "protocol/IProtocol.h"

namespace {
constexpr int kReconnectMs = 2000;
constexpr int kConnectTimeoutMs = 3000;
constexpr int kHeartbeatMs = 1000;
constexpr int kStallReconnectFactor = 3;   // TCP 无响应超过阈值的倍数后断开重连
}

DeviceLink::DeviceLink(IProtocol *protocol, QObject *parent)
    : QObject(parent),
      m_protocol(protocol),
      m_reconnectTimer(new QTimer(this)),
      m_connectTimeout(new QTimer(this)),
      m_heartbeatTimer(new QTimer(this)),
      m_watchTimer(new QTimer(this))
{
    m_protocol->setParent(this);
    // 协议对象与本对象同线程，直连：每帧只刷新时间戳，超时判断放在定时器里
    connect(m_protocol, &IProtocol::frameReceived, this, &DeviceLink::onFrameReceived);

    m_reconnectTimer->setSingleShot(true);
    m_reconnectTimer->setInterval(kReconnectMs);
    connect(m_reconnectTimer, &QTimer::timeout, this, &DeviceLink::tryConnectTcp);

    m_connectTimeout->setSingleShot(true);
    m_connectTimeout->setInterval(kConnectTimeoutMs);
    connect(m_connectTimeout, &QTimer::timeout, this, [this] {
        if (m_tcp && m_tcp->state() != QAbstractSocket::ConnectedState) {
            const QString msg = QString::fromUtf8("连接 %1:%2 超时").arg(m_host).arg(m_remotePort);
            if (msg != m_lastError) {
                log(LogLevel::Warn, msg);
                m_lastError = msg;
            }
            m_tcp->abort();
            scheduleReconnect();
        }
    });

    m_heartbeatTimer->setInterval(kHeartbeatMs);
    connect(m_heartbeatTimer, &QTimer::timeout, this, &DeviceLink::sendHeartbeat);

    connect(m_watchTimer, &QTimer::timeout, this, &DeviceLink::checkDataStall);
}

void DeviceLink::openLink(int mode, const QString &host, quint16 remotePort, quint16 localPort)
{
    cleanup();
    ++m_openAttempt;
    m_wantOpen = false;
    m_mode = mode;
    m_host = host.trimmed();
    m_remotePort = remotePort;
    m_localPort = localPort;
    m_lastError.clear();

    if (mode == TcpClient) {
        m_wantOpen = true;
        m_tcp = new QTcpSocket(this);
        connect(m_tcp, &QTcpSocket::connected, this, &DeviceLink::onTcpConnected);
        connect(m_tcp, &QTcpSocket::disconnected, this, &DeviceLink::onTcpDisconnected);
        connect(m_tcp, &QTcpSocket::readyRead, this, &DeviceLink::onTcpReadyRead);
        connect(m_tcp, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
            m_connectTimeout->stop();
            const QString msg = QString::fromUtf8("TCP: ") + m_tcp->errorString();
            if (msg != m_lastError) {   // 重连失败时同一错误只记一次
                log(LogLevel::Warn, msg);
                m_lastError = msg;
            }
            if (m_tcp->state() != QAbstractSocket::ConnectedState)
                scheduleReconnect();
        });
        log(LogLevel::Info, QString::fromUtf8("TCP 连接 %1:%2 ...").arg(m_host).arg(m_remotePort));
        setState(false, QString::fromUtf8("正在连接 %1:%2").arg(m_host).arg(m_remotePort));
        tryConnectTcp();
        return;
    }

    // UDP：绑定本地端口，向 host:remotePort 发送；从任意来源收包
    m_udpPeer = QHostAddress(m_host);
    if (m_udpPeer.isNull()) {
        log(LogLevel::Error, QString::fromUtf8("UDP 模式下设备地址必须是 IP: \"%1\"").arg(m_host));
        setState(false, QString::fromUtf8("地址无效"));
        emit linkClosed(m_openAttempt, QString::fromUtf8("地址无效"));
        return;
    }
    m_udp = new QUdpSocket(this);
    if (!m_udp->bind(QHostAddress::AnyIPv4, localPort)) {
        log(LogLevel::Error, QString::fromUtf8("UDP 绑定本地端口 %1 失败: %2").arg(localPort).arg(m_udp->errorString()));
        cleanup();
        setState(false, QString::fromUtf8("UDP 绑定失败"));
        emit linkClosed(m_openAttempt, QString::fromUtf8("UDP 绑定失败"));
        return;
    }
    m_wantOpen = true;
    connect(m_udp, &QUdpSocket::readyRead, this, &DeviceLink::onUdpReadyRead);
    const QString desc = QString::fromUtf8("UDP 本地:%1 ⇄ %2:%3").arg(m_udp->localPort()).arg(m_host).arg(m_remotePort);
    log(LogLevel::Info, desc);
    setState(true, desc);
    m_heartbeatTimer->start();
    startDataWatch();
    sendHeartbeat();   // 先发一包，让设备知道上位机地址
}

void DeviceLink::closeLink()
{
    const bool wasOpen = m_wantOpen;
    m_wantOpen = false;
    cleanup();
    if (wasOpen)
        log(LogLevel::Info, QString::fromUtf8("已断开"));
    setState(false, QString::fromUtf8("未连接"));
}

void DeviceLink::send(const QByteArray &data)
{
    writeRaw(data, true);
}

void DeviceLink::tryConnectTcp()
{
    if (!m_wantOpen || !m_tcp)
        return;
    m_tcp->abort();
    m_protocol->reset();
    m_tcp->connectToHost(m_host, m_remotePort);
    m_connectTimeout->start();
}

void DeviceLink::onTcpConnected()
{
    m_connectTimeout->stop();
    m_lastError.clear();
    m_tcp->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    m_tcp->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
    m_protocol->reset();
    const QString desc = QString::fromUtf8("TCP 已连接 %1:%2").arg(m_host).arg(m_remotePort);
    log(LogLevel::Info, desc);
    setState(true, desc);
    m_heartbeatTimer->start();
    startDataWatch();
}

void DeviceLink::onTcpDisconnected()
{
    m_heartbeatTimer->stop();
    stopDataWatch();
    if (m_connected)
        log(LogLevel::Warn, QString::fromUtf8("TCP 连接断开"));
    if (m_wantOpen) {
        setState(false, QString::fromUtf8("连接断开，%1 秒后重连").arg(kReconnectMs / 1000));
        scheduleReconnect();
    }
}

void DeviceLink::onTcpReadyRead()
{
    handleIncoming(m_tcp->readAll());
}

void DeviceLink::onUdpReadyRead()
{
    while (m_udp && m_udp->hasPendingDatagrams()) {
        QByteArray d;
        d.resize(int(m_udp->pendingDatagramSize()));
        QHostAddress from;
        quint16 fromPort = 0;
        const qint64 n = m_udp->readDatagram(d.data(), d.size(), &from, &fromPort);
        if (n <= 0)
            continue;
        d.resize(int(n));
        handleIncoming(d);
    }
}

void DeviceLink::sendHeartbeat()
{
    const QByteArray hb = m_protocol->encodeHeartbeat();
    if (!hb.isEmpty())
        writeRaw(hb, false);   // 心跳不回显，避免刷屏
}

void DeviceLink::onFrameReceived()
{
    if (!m_watchTimer->isActive())
        return;
    m_sinceFrame.restart();   // 每帧路径只做这一件事
    if (m_stalled) {
        m_stalled = false;
        log(LogLevel::Info, QString::fromUtf8("设备数据恢复"));
        emit dataStall(false);
    }
}

void DeviceLink::checkDataStall()
{
    if (!m_connected)
        return;
    const qint64 elapsed = m_sinceFrame.elapsed();
    if (!m_stalled && elapsed >= m_noDataMs) {
        m_stalled = true;   // 同一次无响应只告警一次
        log(LogLevel::Warn, QString::fromUtf8("设备无响应（%1 秒未收到有效数据）").arg(noDataSecondsText()));
        emit dataStall(true);
    }
    if (m_mode == TcpClient && m_tcp && elapsed >= qint64(kStallReconnectFactor) * m_noDataMs) {
        log(LogLevel::Warn, QString::fromUtf8("设备持续无响应，主动断开并重连"));
        m_heartbeatTimer->stop();
        stopDataWatch();
        setState(false, QString::fromUtf8("设备无响应，%1 秒后重连").arg(kReconnectMs / 1000));
        m_tcp->abort();   // 可能同步触发 onTcpDisconnected，重复调度重连无害
        scheduleReconnect();
    }
}

void DeviceLink::startDataWatch()
{
    m_stalled = false;
    m_sinceFrame.start();
    m_watchTimer->start(qBound(20, m_noDataMs / 10, 500));
}

void DeviceLink::stopDataWatch()
{
    m_watchTimer->stop();
    if (m_stalled) {
        m_stalled = false;
        emit dataStall(false);   // 让界面清掉“无数据”提示
    }
}

QString DeviceLink::noDataSecondsText() const
{
    return QString::number(m_noDataMs / 1000.0, 'g', 3);
}

void DeviceLink::handleIncoming(const QByteArray &data)
{
    if (data.isEmpty())
        return;
    emit rxBytes(data.size());
    if (m_rawEcho.load())
        emit rawData(data, true);
    m_protocol->feed(data);
}

void DeviceLink::writeRaw(const QByteArray &data, bool echo)
{
    if (data.isEmpty())
        return;
    qint64 n = -1;
    if (m_tcp && m_tcp->state() == QAbstractSocket::ConnectedState)
        n = m_tcp->write(data);
    else if (m_udp)
        n = m_udp->writeDatagram(data, m_udpPeer, m_remotePort);

    if (n < 0) {
        if (echo)
            log(LogLevel::Warn, QString::fromUtf8("发送失败：未连接"));
        return;
    }
    if (echo && m_rawEcho.load())
        emit rawData(data, false);
}

void DeviceLink::scheduleReconnect()
{
    if (m_wantOpen && m_mode == TcpClient)
        m_reconnectTimer->start();
}

void DeviceLink::cleanup()
{
    m_reconnectTimer->stop();
    m_connectTimeout->stop();
    m_heartbeatTimer->stop();
    stopDataWatch();
    if (m_tcp) {
        m_tcp->disconnect(this);
        m_tcp->abort();
        m_tcp->deleteLater();
        m_tcp = nullptr;
    }
    if (m_udp) {
        m_udp->disconnect(this);
        m_udp->close();
        m_udp->deleteLater();
        m_udp = nullptr;
    }
    m_protocol->reset();
}

void DeviceLink::setState(bool connected, const QString &desc)
{
    m_connected = connected;
    emit connectionChanged(connected, desc);
}

void DeviceLink::log(LogLevel level, const QString &text)
{
    LogEntry e;
    e.timeMs = QDateTime::currentMSecsSinceEpoch();
    e.level = level;
    e.source = sourceHost();
    e.text = text;
    emit localLog(e);
}
