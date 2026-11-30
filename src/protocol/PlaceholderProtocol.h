#pragma once

#include "protocol/IProtocol.h"

// 占位协议 v0 —— CRdS 正式协议确定前用来联调框架，格式见 README.md
//
//   AA 55 | CMD(1) | LEN(2, 小端) | PAYLOAD(LEN) | CRC16-Modbus(2, 小端)
//   CRC 覆盖 CMD、LEN、PAYLOAD
//
//   CMD 0x01 数据: u32 设备时间ms | u8 通道数N | N × float32
//   CMD 0x02 日志: u8 级别(0~3) | UTF-8 文本
//   CMD 0x10 心跳: 无负载（双向）
class PlaceholderProtocol : public IProtocol {
    Q_OBJECT
public:
    enum Cmd : quint8 { CmdData = 0x01, CmdLog = 0x02, CmdHeartbeat = 0x10 };
    static constexpr int kHeaderSize = 5;       // AA 55 CMD LEN(2)
    static constexpr int kMaxPayload = 4096;
    static constexpr int kMaxBuffer = 64 * 1024;

    using IProtocol::IProtocol;

    QString name() const override { return QString::fromUtf8("占位协议 v0"); }
    void feed(const QByteArray &bytes) override;
    void reset() override { m_buf.clear(); }
    QByteArray encodeHeartbeat() const override { return buildFrame(CmdHeartbeat, {}); }

    static QByteArray buildFrame(quint8 cmd, const QByteArray &payload);

private:
    void handleFrame(quint8 cmd, const QByteArray &payload);

    QByteArray m_buf;
};
