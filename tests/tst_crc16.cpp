// 冒烟测试：验证 Qt Test 框架和 host_core 库能被 ctest 正常构建、运行。
#include <QtTest>

#include "protocol/Crc16.h"

namespace {
quint16 crcOf(const QByteArray &bytes)
{
    return crc16Modbus(reinterpret_cast<const uchar *>(bytes.constData()), int(bytes.size()));
}
}

class TestCrc16 : public QObject {
    Q_OBJECT
private slots:
    // CRC16-Modbus 标准校验值
    void standardCheckValue() { QCOMPARE(crcOf(QByteArrayLiteral("123456789")), quint16(0x4B37)); }

    // 空输入返回初值 0xFFFF
    void emptyInput() { QCOMPARE(crc16Modbus(nullptr, 0), quint16(0xFFFF)); }

    // 心跳帧 AA 55 10 00 00 70 05：对 CMD+LEN 三个字节计算，结果小端写在末尾
    void heartbeatFrameCrc()
    {
        const QByteArray body = QByteArray::fromHex("100000");
        QCOMPARE(crcOf(body), quint16(0x0570));
    }
};

QTEST_GUILESS_MAIN(TestCrc16)
#include "tst_crc16.moc"
