#pragma once

#include <QByteArray>
#include <QObject>

#include "core/Types.h"

// 协议解析接口。
// 通信层只管收发字节，把收到的字节流原样 feed() 进来；
// 协议层负责拆包/粘包/校验，解析出结构化数据后通过信号发出。
// CRdS 正式协议确定后，新写一个 IProtocol 子类替换 PlaceholderProtocol 即可，
// 通信层和界面都不需要改。
class IProtocol : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~IProtocol() override = default;

    virtual QString name() const = 0;

    // 喂入一段收到的原始字节（TCP 可能是半帧/多帧，UDP 是一个数据报）
    virtual void feed(const QByteArray &bytes) = 0;

    // 连接重建时清空内部缓冲
    virtual void reset() = 0;

    // 上位机周期性发送的心跳帧；返回空则不发心跳
    virtual QByteArray encodeHeartbeat() const { return {}; }

signals:
    void dataFrame(const DataFrame &frame);
    void logEntry(const LogEntry &entry);
    void frameReceived(int cmd);          // 任意合法帧，用于统计
    void frameError(const QString &msg);  // 校验失败、长度异常、未知命令等
};
