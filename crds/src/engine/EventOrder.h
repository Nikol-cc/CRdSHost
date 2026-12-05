// 按产生顺序发送一批“拟合结果”和夹在其中的“事件”（故障）（S2.8b-2a）。
// 引擎回调在处理线程里把结果和故障分别放进两个缓冲，界面线程定时一次取出。
// 只要记下每个事件放进缓冲时已有多少条结果，取出时据此分段发送，就能保证
// “故障之前的旧拟合”先到、“故障之后的新拟合”后到（报警判定靠这个顺序区分信号是否已经恢复）。
// 纯 C++17，不依赖 Qt。
#pragma once

#include <cstddef>

namespace crds {

// rowCount：这一批结果的条数；eventCount：事件个数。
// rowsBefore(i)：第 i 个事件放进缓冲时已有的结果条数（按事件先后不减；超过 rowCount 时按 rowCount 处理，
//                比前一个事件还小时视为与前一个相同）。
// emitRows(begin, end)：发送 [begin, end) 这一段结果，只在这一段非空时调用；emitEvent(i)：发送第 i 个事件。
template <class RowsBefore, class EmitRows, class EmitEvent>
void emitInOrder(size_t rowCount, size_t eventCount, RowsBefore rowsBefore, EmitRows emitRows, EmitEvent emitEvent)
{
    size_t pos = 0;
    for (size_t i = 0; i < eventCount; ++i) {
        size_t cut = rowsBefore(i);
        if (cut > rowCount)
            cut = rowCount;
        if (cut > pos) {
            emitRows(pos, cut);
            pos = cut;
        }
        emitEvent(i);
    }
    if (pos < rowCount)
        emitRows(pos, rowCount);
}

} // namespace crds
