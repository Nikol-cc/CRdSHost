// DeviceLink 单元测试
// I-4：打开失败且不会再重试时发出 linkClosed，TCP 自动重连期间不发。
// I-5：设备无响应检测（dataStall 告警/恢复、同一无响应期只告警一次、TCP 3N 主动断开重连）。
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <QtTest>

#include <utility>

#include "link/DeviceLink.h"
#include "protocol/PlaceholderProtocol.h"

namespace {
QByteArray heartbeatFrame()
{
    return PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdHeartbeat, {});
}

// 收集 DeviceLink 的本地日志文本（直连，同一线程）
void collectLogs(DeviceLink &link, QStringList &out)
{
    QObject::connect(&link, &DeviceLink::localLog, &link, [&out](const LogEntry &e) { out << e.text; });
}

// 等上位机发来的第一包（打开时的心跳），返回上位机 UDP 本地端口；失败返回 0
quint16 waitHostPort(QUdpSocket &dev)
{
    QElapsedTimer t;
    t.start();
    while (!dev.hasPendingDatagrams() && t.elapsed() < 3000)
        QTest::qWait(20);
    if (!dev.hasPendingDatagrams())
        return 0;
    QByteArray buf(int(dev.pendingDatagramSize()), '\0');
    QHostAddress from;
    quint16 port = 0;
    dev.readDatagram(buf.data(), buf.size(), &from, &port);
    return port;
}
}  // namespace

class TestDeviceLink : public QObject {
    Q_OBJECT
private slots:
    // UDP 模式下设备地址不是 IP：打开失败，发出 linkClosed，编号对应第 1 次打开
    void udpInvalidAddressEmitsLinkClosed()
    {
        DeviceLink link(new PlaceholderProtocol);
        QSignalSpy closed(&link, &DeviceLink::linkClosed);
        link.openLink(DeviceLink::Udp, QStringLiteral("abc"), 9000, 0);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(closed.at(0).at(0).toULongLong(), 1ULL);
    }

    // UDP 本地端口被独占：绑定失败，发出 linkClosed；同一对象第 2 次打开，编号为 2
    void udpBindFailureEmitsLinkClosed()
    {
        QUdpSocket blocker;
        QVERIFY(blocker.bind(QHostAddress::AnyIPv4, 0, QAbstractSocket::DontShareAddress));
        const quint16 busyPort = blocker.localPort();

        DeviceLink link(new PlaceholderProtocol);
        QSignalSpy closed(&link, &DeviceLink::linkClosed);
        link.openLink(DeviceLink::Udp, QStringLiteral("abc"), 9000, 0);
        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), 9000, busyPort);
        QCOMPARE(closed.count(), 2);
        QCOMPARE(closed.at(1).at(0).toULongLong(), 2ULL);
    }

    // UDP 正常打开：不发 linkClosed
    void udpOpenOk()
    {
        DeviceLink link(new PlaceholderProtocol);
        QSignalSpy closed(&link, &DeviceLink::linkClosed);
        QSignalSpy conn(&link, &DeviceLink::connectionChanged);
        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), 9000, 0);
        QCOMPARE(closed.count(), 0);
        QVERIFY(!conn.isEmpty());
        QCOMPARE(conn.last().at(0).toBool(), true);
        link.closeLink();
        QCOMPARE(closed.count(), 0);  // 用户主动断开不算“打开失败”
    }

    // TCP 连接一个没人监听的端口：持续自动重连，不发 linkClosed
    void tcpRefusedKeepsReconnecting()
    {
        quint16 port = 0;
        {
            QTcpServer srv;
            QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
            port = srv.serverPort();
        }  // 关闭后该端口无人监听

        DeviceLink link(new PlaceholderProtocol);
        QSignalSpy closed(&link, &DeviceLink::linkClosed);
        QSignalSpy conn(&link, &DeviceLink::connectionChanged);
        link.openLink(DeviceLink::TcpClient, QStringLiteral("127.0.0.1"), port, 0);
        QTest::qWait(2600);  // 覆盖首次拒绝 + 2 s 后的一次重连
        QCOMPARE(closed.count(), 0);
        for (const auto &args : std::as_const(conn))
            QCOMPARE(args.at(0).toBool(), false);
        link.closeLink();
    }

    // UDP：设备一直不发数据 → 告警一次；持续无数据不重复告警；收到合法帧 → 恢复
    void udpStallWarnsOnceAndRecovers()
    {
        QUdpSocket dev;
        QVERIFY(dev.bind(QHostAddress::LocalHost, 0));

        QStringList logs;  // 先于 link 构造，保证比 link 活得久
        DeviceLink link(new PlaceholderProtocol);
        link.setStallTimeoutMs(300);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        collectLogs(link, logs);

        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), dev.localPort(), 0);
        const quint16 hostPort = waitHostPort(dev);
        QVERIFY(hostPort != 0);

        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 1, 3000);
        QCOMPARE(stall.at(0).at(0).toBool(), true);

        QTest::qWait(800);  // 继续无数据：同一次无响应期间不再告警
        QCOMPARE(stall.count(), 1);
        QCOMPARE(logs.filter(QString::fromUtf8("设备无响应（")).size(), 1);

        dev.writeDatagram(heartbeatFrame(), QHostAddress::LocalHost, hostPort);
        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 2, 3000);
        QCOMPARE(stall.at(1).at(0).toBool(), false);
        QCOMPARE(logs.filter(QString::fromUtf8("设备数据恢复")).size(), 1);

        link.closeLink();
        QCOMPARE(stall.count(), 2);  // 未处于无响应时断开，不再发信号
    }

    // UDP：设备持续发合法帧 → 不告警
    void udpSteadyFramesNoStall()
    {
        QUdpSocket dev;
        QVERIFY(dev.bind(QHostAddress::LocalHost, 0));

        DeviceLink link(new PlaceholderProtocol);
        link.setStallTimeoutMs(600);
        QSignalSpy stall(&link, &DeviceLink::dataStall);

        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), dev.localPort(), 0);
        const quint16 hostPort = waitHostPort(dev);
        QVERIFY(hostPort != 0);

        QTimer feeder;
        feeder.setInterval(100);
        QObject::connect(&feeder, &QTimer::timeout, &dev, [&dev, hostPort] {
            dev.writeDatagram(heartbeatFrame(), QHostAddress::LocalHost, hostPort);
        });
        feeder.start();
        QTest::qWait(1500);
        feeder.stop();
        QCOMPARE(stall.count(), 0);
        link.closeLink();
    }

    // UDP：无响应期间用户断开 → 发 dataStall(false)（不记恢复日志），界面据此复位
    void udpCloseWhileStalledClears()
    {
        QUdpSocket dev;
        QVERIFY(dev.bind(QHostAddress::LocalHost, 0));

        QStringList logs;
        DeviceLink link(new PlaceholderProtocol);
        link.setStallTimeoutMs(200);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        collectLogs(link, logs);

        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), dev.localPort(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 1, 3000);
        link.closeLink();
        QCOMPARE(stall.count(), 2);
        QCOMPARE(stall.at(1).at(0).toBool(), false);
        QCOMPARE(logs.filter(QString::fromUtf8("设备数据恢复")).size(), 0);
    }

    // TCP：连上但设备不发数据 → N 告警；3N 主动断开；2 s 后自动重连；
    // 重连仍属同一无响应期，不重复告警；新连接上收到合法帧 → 恢复
    void tcpStallDisconnectsAndReconnects()
    {
        QTcpServer srv;
        QVERIFY(srv.listen(QHostAddress::LocalHost, 0));

        QStringList logs;
        DeviceLink link(new PlaceholderProtocol);
        link.setStallTimeoutMs(300);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        QSignalSpy conn(&link, &DeviceLink::connectionChanged);
        collectLogs(link, logs);

        link.openLink(DeviceLink::TcpClient, QStringLiteral("127.0.0.1"), srv.serverPort(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(srv.hasPendingConnections(), 3000);
        QTcpSocket *first = srv.nextPendingConnection();
        QVERIFY(first);

        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 1, 3000);
        QCOMPARE(stall.at(0).at(0).toBool(), true);

        // 3N 后上位机主动断开：服务端看到连接关闭
        QTRY_COMPARE_WITH_TIMEOUT(first->state(), QAbstractSocket::UnconnectedState, 3000);
        QVERIFY(logs.filter(QString::fromUtf8("主动断开并重连")).size() >= 1);
        bool sawDisconnect = false;
        for (const auto &args : std::as_const(conn))
            if (!args.at(0).toBool() && args.at(1).toString().contains(QString::fromUtf8("重连")))
                sawDisconnect = true;
        QVERIFY(sawDisconnect);

        // 2 s 后自动重连
        QTRY_VERIFY_WITH_TIMEOUT(srv.hasPendingConnections(), 5000);
        QTcpSocket *second = srv.nextPendingConnection();
        QVERIFY(second);
        QCOMPARE(stall.count(), 1);
        QCOMPARE(logs.filter(QString::fromUtf8("设备无响应（")).size(), 1);

        second->write(heartbeatFrame());
        second->flush();
        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 2, 3000);
        QCOMPARE(stall.at(1).at(0).toBool(), false);
        QCOMPARE(logs.filter(QString::fromUtf8("设备数据恢复")).size(), 1);

        link.closeLink();
    }
};

QTEST_GUILESS_MAIN(TestDeviceLink)
#include "tst_devicelink.moc"
