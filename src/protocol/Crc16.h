#pragma once

#include <QtGlobal>

// CRC16-Modbus：多项式 0xA001（反射的 0x8005），初值 0xFFFF
// 校验值: crc16Modbus("123456789") == 0x4B37
inline quint16 crc16Modbus(const uchar *data, int len)
{
    quint16 crc = 0xFFFF;
    for (int i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc & 1) ? quint16((crc >> 1) ^ 0xA001) : quint16(crc >> 1);
    }
    return crc;
}
