// DataStore 单元测试（I-3）：时间轴对齐、u32 回绕、跳变重新对齐、容量上限、通道数变化、清空、越界取值。
#include <QSignalSpy>
#include <QtTest>

#include <cmath>

#include "core/DataStore.h"

namespace {

constexpr qint64 kHostBase = 1700000000000LL;  // 任意 epoch 毫秒基准

DataFrame frame(quint32 devMs, qint64 hostOffsetMs, const QVector<float> &values)
{
    DataFrame f;
    f.deviceTimeMs = devMs;
    f.hostTimeMs = kHostBase + hostOffsetMs;
    f.values = values;
    return f;
}

} // namespace

class TestDataStore : public QObject {
    Q_OBJECT
private slots:
    // 1. 设备时间每帧加 10 ms，x 依次为 0、0.01、0.02 …
    void deviceTimeSteps()
    {
        DataStore s;
        for (int i = 0; i < 5; ++i)
            s.append(frame(quint32(1000 + 10 * i), 10 * i, {float(i)}));
        QCOMPARE(s.channelCount(), 1);
        const auto &pts = s.series(0);
        QCOMPARE(int(pts.size()), 5);
        for (int i = 0; i < 5; ++i) {
            QVERIFY2(qAbs(pts[size_t(i)].x() - 0.01 * i) < 1e-12,
                     qPrintable(QStringLiteral("i=%1 x=%2").arg(i).arg(pts[size_t(i)].x(), 0, 'g', 15)));
            QCOMPARE(pts[size_t(i)].y(), double(i));
        }
        QVERIFY(qAbs(s.latestX() - 0.04) < 1e-12);
    }

    // 2. u32 回绕：设备时间 0xFFFFFFF0 → 0x00000000 → 0x00000010，x 连续递增（每步 16 ms）
    void deviceTimeWraparound()
    {
        DataStore s;
        const quint32 devs[] = {0xFFFFFFF0u, 0x00000000u, 0x00000010u};
        for (int i = 0; i < 3; ++i)
            s.append(frame(devs[i], 16 * i, {1.0f}));
        const auto &pts = s.series(0);
        QCOMPARE(int(pts.size()), 3);
        QVERIFY(qAbs(pts[0].x() - 0.000) < 1e-12);
        QVERIFY(qAbs(pts[1].x() - 0.016) < 1e-12);
        QVERIFY(qAbs(pts[2].x() - 0.032) < 1e-12);
    }

    // 3a. 设备时间往回跳（设备重启）：x 不回退，以上位机时间重新对齐，之后按设备增量继续
    void deviceTimeJumpBackward()
    {
        DataStore s;
        for (int i = 0; i < 10; ++i)
            s.append(frame(quint32(500000 + 10 * i), 10 * i, {1.0f}));  // x = 0 … 0.09
        const double before = s.latestX();
        s.append(frame(5, 2000, {2.0f}));  // 设备重启，时间回到 5 ms；上位机已过 2 s
        QVERIFY2(s.latestX() >= before, "x 不能回退");
        QVERIFY2(qAbs(s.latestX() - 2.0) < 1e-9, qPrintable(QString::number(s.latestX(), 'g', 15)));
        s.append(frame(15, 2010, {3.0f}));  // 之后仍按设备增量推进
        QVERIFY(qAbs(s.latestX() - 2.01) < 1e-9);
    }

    // 3b. 设备时间往前跳超过 60 s：不跳到很远的地方，以上位机时间重新对齐
    void deviceTimeJumpForward()
    {
        DataStore s;
        s.append(frame(1000, 0, {1.0f}));
        s.append(frame(1010, 10, {1.0f}));
        s.append(frame(1010 + 3600000, 20, {1.0f}));  // 设备时间前跳 1 小时，上位机只过了 10 ms
        QVERIFY2(s.latestX() < 1.0, qPrintable(QString::number(s.latestX(), 'g', 15)));
        QVERIFY(s.latestX() >= 0.01);
    }

    // 3c. 上位机时间早于已有最后一点时，重新对齐也不能让 x 回退
    void realignNeverGoesBackward()
    {
        DataStore s;
        for (int i = 0; i < 100; ++i)
            s.append(frame(quint32(10 * i), 0, {1.0f}));  // 上位机时间不动，设备推进到 x = 0.99
        const double before = s.latestX();
        s.append(frame(0xFFFF0000u, 0, {1.0f}));  // 大跳变，上位机时间仍为 0
        QVERIFY(s.latestX() >= before);
    }

    // 4. 容量上限：容量 100，写 150 帧，每个通道保留最后 100 个点
    void capacityLimit()
    {
        DataStore s(100);
        for (int i = 0; i < 150; ++i)
            s.append(frame(quint32(10 * i), 10 * i, {float(i), float(-i)}));
        QCOMPARE(s.channelCount(), 2);
        for (int ch = 0; ch < 2; ++ch) {
            const auto &pts = s.series(ch);
            QCOMPARE(int(pts.size()), 100);
            QVERIFY(qAbs(pts.front().x() - 0.50) < 1e-12);
            QVERIFY(qAbs(pts.back().x() - 1.49) < 1e-12);
        }
        QCOMPARE(s.series(0).front().y(), 50.0);
        QCOMPARE(s.lastValue(1), -149.0);
    }

    // 5. 通道数 2 → 4：发出 channelCountChanged(4)，新通道正常写入
    void channelCountGrows()
    {
        DataStore s;
        QSignalSpy spy(&s, &DataStore::channelCountChanged);
        s.append(frame(0, 0, {1, 2}));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(0).toInt(), 2);
        s.append(frame(10, 10, {1, 2}));
        QCOMPARE(spy.count(), 1);  // 通道数不变不发信号
        s.append(frame(20, 20, {1, 2, 3, 4}));
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.last().at(0).toInt(), 4);
        QCOMPARE(s.channelCount(), 4);
        QCOMPARE(int(s.series(3).size()), 1);
        QCOMPARE(s.lastValue(3), 4.0);
        QVERIFY(qAbs(s.series(3).back().x() - 0.02) < 1e-12);
        QCOMPARE(int(s.series(0).size()), 3);
    }

    // 6. clear() 发出 channelCountChanged(0)，下一帧从 x = 0 重新开始
    void clearResets()
    {
        DataStore s;
        for (int i = 0; i < 5; ++i)
            s.append(frame(quint32(10 * i), 10 * i, {1, 2}));
        QSignalSpy spy(&s, &DataStore::channelCountChanged);
        s.clear();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(0).toInt(), 0);
        QCOMPARE(s.channelCount(), 0);
        QCOMPARE(s.latestX(), 0.0);
        s.append(frame(777777, 99999, {5}));
        QCOMPARE(s.channelCount(), 1);
        QCOMPARE(s.series(0).front().x(), 0.0);
        QCOMPARE(s.latestX(), 0.0);
    }

    // 7. lastValue() 对越界通道或空存储返回 NaN
    void lastValueOutOfRange()
    {
        DataStore s;
        QVERIFY(std::isnan(s.lastValue(0)));
        s.append(frame(0, 0, {1.5f, 2.5f}));
        QCOMPARE(s.lastValue(0), 1.5);
        QCOMPARE(s.lastValue(1), 2.5);
        QVERIFY(std::isnan(s.lastValue(-1)));
        QVERIFY(std::isnan(s.lastValue(2)));
    }
};

QTEST_GUILESS_MAIN(TestDataStore)
#include "tst_datastore.moc"
