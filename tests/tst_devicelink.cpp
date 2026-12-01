// DeviceLink 单元测试：
//   I-4 打开失败且不会再重试时发出 linkClosed，TCP 自动重连期间不发；
//   I-5 连接后超时无合法帧发 dataStall(true) 且只发一次，收到合法帧后 dataStall(false)；TCP 超过 3N 断开重连。
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QtTest>

#include <utility>

#include "link/DeviceLink.h"
#include "protocol/PlaceholderProtocol.h"

namespace {

// 取一个当前空闲的 UDP 端口
quint16 freeUdpPort()
{
    QUdpSocket s;
    s.bind(QHostAddress::LocalHost, 0);
    return s.localPort();
}

// 一个 0 通道的合法数据帧
QByteArray validDataFrame()
{
    return PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdData, QByteArray(5, '\0'));
}

} // namespace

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

    // I-5：UDP 连接后无数据 → 告警一次；持续无数据不重复告警；收到合法帧 → 恢复
    void udpNoDataStallAndRecover()
    {
        QUdpSocket peer;  // 充当设备端，接收上位机心跳（不回应）
        QVERIFY(peer.bind(QHostAddress::LocalHost, 0));
        const quint16 localPort = freeUdpPort();

        DeviceLink link(new PlaceholderProtocol);
        link.setNoDataTimeoutMs(300);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), peer.localPort(), localPort);

        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 1, 3000);
        QCOMPARE(stall.at(0).at(0).toBool(), true);
        QTest::qWait(700);
        QCOMPARE(stall.count(), 1);  // 同一次无响应只告警一次；UDP 不断开

        QCOMPARE(peer.writeDatagram(validDataFrame(), QHostAddress::LocalHost, localPort),
                 qint64(validDataFrame().size()));
        QTRY_COMPARE_WITH_TIMEOUT(stall.count(), 2, 3000);
        QCOMPARE(stall.at(1).at(0).toBool(), false);

        link.closeLink();
        QCOMPARE(stall.count(), 2);  // 未处于无数据状态时断开不再发
    }

    // I-5：UDP 持续收到合法帧时不告警
    void udpSteadyDataNoStall()
    {
        QUdpSocket peer;
        QVERIFY(peer.bind(QHostAddress::LocalHost, 0));
        const quint16 localPort = freeUdpPort();

        DeviceLink link(new PlaceholderProtocol);
        link.setNoDataTimeoutMs(300);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        link.openLink(DeviceLink::Udp, QStringLiteral("127.0.0.1"), peer.localPort(), localPort);
        for (int i = 0; i < 10; ++i) {
            peer.writeDatagram(validDataFrame(), QHostAddress::LocalHost, localPort);
            QTest::qWait(80);
        }
        QCOMPARE(stall.count(), 0);
        link.closeLink();
    }

    // I-5：TCP 已连接但设备一直不发数据 → 告警，超过 3N 主动断开并重连（不发 linkClosed）
    void tcpNoDataReconnects()
    {
        QTcpServer srv;
        QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
        int accepted = 0;
        connect(&srv, &QTcpServer::newConnection, this, [&srv, &accepted] {
            while (QTcpSocket *s = srv.nextPendingConnection()) {
                s->setParent(&srv);  // 保持连接但从不发数据
                ++accepted;
            }
        });

        DeviceLink link(new PlaceholderProtocol);
        link.setNoDataTimeoutMs(200);
        QSignalSpy stall(&link, &DeviceLink::dataStall);
        QSignalSpy closed(&link, &DeviceLink::linkClosed);
        link.openLink(DeviceLink::TcpClient, QStringLiteral("127.0.0.1"), srv.serverPort(), 0);

        QTRY_COMPARE_WITH_TIMEOUT(accepted, 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!stall.isEmpty(), 3000);
        QCOMPARE(stall.at(0).at(0).toBool(), true);
        // 600 ms 无数据后断开，2 s 后重连成功
        QTRY_VERIFY_WITH_TIMEOUT(accepted >= 2, 6000);
        QVERIFY(stall.count() >= 2);
        QCOMPARE(stall.at(1).at(0).toBool(), false);  // 断开时清除无数据状态
        QCOMPARE(closed.count(), 0);
        link.closeLink();
    }
};

QTEST_GUILESS_MAIN(TestDeviceLink)
#include "tst_devicelink.moc"
