// PlaceholderProtocol 解析单元测试（I-2 / #16）
// 覆盖：完整帧、半包、粘包、垃圾字节、CRC 错误、超长长度、未知命令、
// 负载长度不符、0/255 通道、日志帧、reset、心跳帧字节。
#include <QtTest>

#include <cstring>

#include "protocol/PlaceholderProtocol.h"

namespace {

const QByteArray kHead("\xAA\x55", 2);

void appendU32(QByteArray &b, quint32 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 24) & 0xFF));
}

// 数据帧负载：u32 设备时间 | u8 通道数 | N × float32（小端）
QByteArray dataPayload(quint32 deviceTimeMs, const QVector<float> &values)
{
    QByteArray b;
    appendU32(b, deviceTimeMs);
    b.append(char(quint8(values.size())));
    for (const float v : values) {
        quint32 raw = 0;
        std::memcpy(&raw, &v, sizeof raw);
        appendU32(b, raw);
    }
    return b;
}

QByteArray dataFrame(quint32 deviceTimeMs, const QVector<float> &values)
{
    return PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdData, dataPayload(deviceTimeMs, values));
}

QByteArray logFrame(quint8 level, const QString &text)
{
    QByteArray payload;
    payload.append(char(level));
    payload.append(text.toUtf8());
    return PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdLog, payload);
}

int count(const QSignalSpy &spy) { return int(spy.size()); }

DataFrame frameAt(const QSignalSpy &spy, int i) { return spy.at(i).at(0).value<DataFrame>(); }

// 一个协议对象和它四个信号的计数器
struct Fixture {
    PlaceholderProtocol proto;
    QSignalSpy data{&proto, &IProtocol::dataFrame};
    QSignalSpy log{&proto, &IProtocol::logEntry};
    QSignalSpy err{&proto, &IProtocol::frameError};
    QSignalSpy recv{&proto, &IProtocol::frameReceived};
};

} // namespace

class TestPlaceholderProtocol : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // Qt5 的 QSignalSpy 需要自定义类型已注册
        qRegisterMetaType<DataFrame>();
        qRegisterMetaType<LogEntry>();
    }

    // 1. 一个完整的数据帧
    void singleDataFrame()
    {
        Fixture fx;
        const QByteArray frame = dataFrame(1000, {1.5f, -2.25f, 100.0f});
        QCOMPARE(int(frame.indexOf(kHead, 1)), -1);   // 前提：帧内没有第二个帧头

        fx.proto.feed(frame);

        QCOMPARE(count(fx.data), 1);
        QCOMPARE(count(fx.recv), 1);
        QCOMPARE(fx.recv.at(0).at(0).toInt(), int(PlaceholderProtocol::CmdData));
        QCOMPARE(count(fx.err), 0);
        const DataFrame f = frameAt(fx.data, 0);
        QCOMPARE(f.deviceTimeMs, quint32(1000));
        QCOMPARE(int(f.values.size()), 3);
        QCOMPARE(f.values.at(0), 1.5f);
        QCOMPARE(f.values.at(1), -2.25f);
        QCOMPARE(f.values.at(2), 100.0f);
        QVERIFY(f.hostTimeMs > 0);
    }

    // 2. 半包：1 字节 + 3 字节 + 剩余，只输出一帧
    void halfPacket()
    {
        Fixture fx;
        const QByteArray frame = dataFrame(1000, {1.5f, -2.25f, 100.0f});

        fx.proto.feed(frame.left(1));
        QCOMPARE(count(fx.data), 0);
        fx.proto.feed(frame.mid(1, 3));
        QCOMPARE(count(fx.data), 0);
        fx.proto.feed(frame.mid(4));

        QCOMPARE(count(fx.data), 1);
        QCOMPARE(count(fx.err), 0);
        const DataFrame f = frameAt(fx.data, 0);
        QCOMPARE(f.deviceTimeMs, quint32(1000));
        QCOMPARE(int(f.values.size()), 3);
        QCOMPARE(f.values.at(2), 100.0f);
    }

    // 3. 粘包：三帧一次 feed，顺序正确
    void stickyPackets()
    {
        Fixture fx;
        const QByteArray bytes = dataFrame(1, {1.0f}) + dataFrame(2, {2.0f}) + dataFrame(3, {3.0f});

        fx.proto.feed(bytes);

        QCOMPARE(count(fx.data), 3);
        QCOMPARE(count(fx.err), 0);
        for (int i = 0; i < 3; ++i) {
            const DataFrame f = frameAt(fx.data, i);
            QCOMPARE(f.deviceTimeMs, quint32(i + 1));
            QCOMPARE(f.values.at(0), float(i + 1));
        }
    }

    // 4. 帧头前的垃圾字节（含单独的 0xAA，以及紧贴帧头的 0xAA）
    void garbageBeforeHeader()
    {
        Fixture fx;
        const QByteArray garbage = QByteArray::fromHex("00AA13AAFF55AA");
        QCOMPARE(int(garbage.indexOf(kHead)), -1);    // 前提：垃圾里没有完整帧头
        const QByteArray frame = dataFrame(2000, {3.0f});

        fx.proto.feed(garbage + frame);

        QCOMPARE(count(fx.data), 1);
        QCOMPARE(count(fx.err), 0);
        QCOMPARE(frameAt(fx.data, 0).deviceTimeMs, quint32(2000));

        // 垃圾和帧分两次到达，同样能解析
        Fixture fx2;
        fx2.proto.feed(garbage);
        fx2.proto.feed(frame);
        QCOMPARE(count(fx2.data), 1);
        QCOMPARE(count(fx2.err), 0);
    }

    // 5. CRC 错误：一次 frameError，后面的正确帧照常解析
    void crcErrorThenValid()
    {
        Fixture fx;
        QByteArray bad = dataFrame(10, {1.0f});
        bad[bad.size() - 1] = char(quint8(bad.at(bad.size() - 1)) ^ 0xFF);
        QCOMPARE(int(bad.indexOf(kHead, 1)), -1);
        const QByteArray good = dataFrame(11, {2.0f});

        fx.proto.feed(bad + good);

        QCOMPARE(count(fx.err), 1);
        QVERIFY(fx.err.at(0).at(0).toString().contains(QString::fromUtf8("CRC")));
        QCOMPARE(count(fx.data), 1);
        QCOMPARE(frameAt(fx.data, 0).deviceTimeMs, quint32(11));
        QCOMPARE(frameAt(fx.data, 0).values.at(0), 2.0f);
    }

    // 6. 长度字段 > 4096：frameError，并能重新同步到后面的正确帧
    void oversizedLength()
    {
        Fixture fx;
        // AA 55 01 LEN=0x1001(4097)
        const QByteArray fake = QByteArray::fromHex("AA55010110");
        const QByteArray good = dataFrame(20, {0.5f});

        fx.proto.feed(fake + good);

        QCOMPARE(count(fx.err), 1);
        QCOMPARE(count(fx.data), 1);
        QCOMPARE(frameAt(fx.data, 0).deviceTimeMs, quint32(20));

        // 边界：长度恰好 4096 不算异常，完整的日志帧可以正常解析
        Fixture fx2;
        const QByteArray big = PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdLog,
                                                               QByteArray(1, char(1)) + QByteArray(4095, 'a'));
        fx2.proto.feed(big);
        QCOMPARE(count(fx2.err), 0);
        QCOMPARE(count(fx2.log), 1);
    }

    // 7. 未知命令
    void unknownCommand()
    {
        Fixture fx;
        fx.proto.feed(PlaceholderProtocol::buildFrame(0x77, QByteArray::fromHex("0102")));

        QCOMPARE(count(fx.err), 1);
        QCOMPARE(count(fx.recv), 0);
        QCOMPARE(count(fx.data), 0);
        QCOMPARE(count(fx.log), 0);

        // 之后的正确帧不受影响
        fx.proto.feed(dataFrame(5, {1.0f}));
        QCOMPARE(count(fx.data), 1);
    }

    // 8. 数据帧负载长度与通道数不符（多了、少了、不足 5 字节）
    void dataLengthMismatch()
    {
        Fixture fx;
        QByteArray shortPayload = dataPayload(1, {1.0f, 2.0f});
        shortPayload.chop(4);                       // 声明 2 通道，只带 1 个值
        fx.proto.feed(PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdData, shortPayload));
        QCOMPARE(count(fx.err), 1);

        QByteArray longPayload = dataPayload(1, {1.0f});
        longPayload.append(QByteArray(4, '\0'));   // 声明 1 通道，带 2 个值
        fx.proto.feed(PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdData, longPayload));
        QCOMPARE(count(fx.err), 2);

        fx.proto.feed(PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdData, QByteArray(4, '\0')));
        QCOMPARE(count(fx.err), 3);

        QCOMPARE(count(fx.data), 0);
        QCOMPARE(count(fx.recv), 0);
    }

    // 9. 0 通道和 255 通道
    void zeroAndMaxChannels()
    {
        Fixture fx;
        fx.proto.feed(dataFrame(7, {}));
        QCOMPARE(count(fx.err), 0);
        QCOMPARE(count(fx.data), 1);
        QCOMPARE(frameAt(fx.data, 0).deviceTimeMs, quint32(7));
        QVERIFY(frameAt(fx.data, 0).values.isEmpty());

        QVector<float> values;
        values.reserve(255);
        for (int i = 0; i < 255; ++i)
            values.append(float(i) * 0.25f);
        fx.proto.feed(dataFrame(30, values));
        QCOMPARE(count(fx.err), 0);
        QCOMPARE(count(fx.data), 2);
        const DataFrame f = frameAt(fx.data, 1);
        QCOMPARE(f.deviceTimeMs, quint32(30));
        QCOMPARE(int(f.values.size()), 255);
        for (int i = 0; i < 255; ++i)
            QCOMPARE(f.values.at(i), float(i) * 0.25f);
    }

    // 10. 日志帧：级别截断到 0~3，中文 UTF-8 文本
    void logFrames()
    {
        Fixture fx;
        const QString text = QString::fromUtf8("腔衰荡时间异常：τ=12.3 µs");

        fx.proto.feed(logFrame(1, text) + logFrame(7, text) + logFrame(255, QString()));

        QCOMPARE(count(fx.err), 0);
        QCOMPARE(count(fx.log), 3);
        QCOMPARE(count(fx.recv), 3);
        QCOMPARE(fx.recv.at(0).at(0).toInt(), int(PlaceholderProtocol::CmdLog));

        const LogEntry e0 = fx.log.at(0).at(0).value<LogEntry>();
        QCOMPARE(int(e0.level), int(LogLevel::Info));
        QCOMPARE(e0.text, text);
        QCOMPARE(e0.source, sourceDevice());
        QVERIFY(e0.timeMs > 0);

        const LogEntry e1 = fx.log.at(1).at(0).value<LogEntry>();
        QCOMPARE(int(e1.level), int(LogLevel::Error));
        QCOMPARE(e1.text, text);

        const LogEntry e2 = fx.log.at(2).at(0).value<LogEntry>();
        QCOMPARE(int(e2.level), int(LogLevel::Error));
        QVERIFY(e2.text.isEmpty());

        // 空负载的日志帧是错误
        fx.proto.feed(PlaceholderProtocol::buildFrame(PlaceholderProtocol::CmdLog, QByteArray()));
        QCOMPARE(count(fx.err), 1);
        QCOMPARE(count(fx.log), 3);
    }

    // 11. reset() 丢弃残留的半包
    void resetDropsPartial()
    {
        Fixture fx;
        const QByteArray frame = dataFrame(40, {7.0f, 8.0f});
        QCOMPARE(int(frame.indexOf(kHead, 1)), -1);

        fx.proto.feed(frame.left(8));
        fx.proto.reset();
        fx.proto.feed(frame.mid(8));                // 剩余部分没有帧头，应被丢弃
        QCOMPARE(count(fx.data), 0);

        fx.proto.feed(frame);                       // 之后完整帧正常解析
        QCOMPARE(count(fx.data), 1);
        QCOMPARE(frameAt(fx.data, 0).deviceTimeMs, quint32(40));
        QCOMPARE(frameAt(fx.data, 0).values.at(1), 8.0f);
    }

    // 12. 心跳帧字节
    void heartbeatBytes()
    {
        PlaceholderProtocol proto;
        QCOMPARE(proto.encodeHeartbeat(), QByteArray::fromHex("AA551000007005"));

        // 收到心跳：只计 frameReceived，不产生数据或错误
        Fixture fx;
        fx.proto.feed(proto.encodeHeartbeat());
        QCOMPARE(count(fx.recv), 1);
        QCOMPARE(fx.recv.at(0).at(0).toInt(), int(PlaceholderProtocol::CmdHeartbeat));
        QCOMPARE(count(fx.data), 0);
        QCOMPARE(count(fx.err), 0);
    }
};

QTEST_GUILESS_MAIN(TestPlaceholderProtocol)
#include "tst_placeholderprotocol.moc"
