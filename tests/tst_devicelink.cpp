// DeviceLink 单元测试（I-4）：打开失败且不会再重试时发出 linkClosed，TCP 自动重连期间不发。
#include <QSignalSpy>
#include <QTcpServer>
#include <QUdpSocket>
#include <QtTest>

#include <utility>

#include "link/DeviceLink.h"
#include "protocol/PlaceholderProtocol.h"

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
};

QTEST_GUILESS_MAIN(TestDeviceLink)
#include "tst_devicelink.moc"
