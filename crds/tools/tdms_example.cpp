// 写一个 TDMS 示例文件，用来和 NI 的工具或 Python npTDMS 核对互通（见 tools/tdms_check.py、docs/tdms.md）
// 用法：crds_tdms_example [输出路径]，默认 crds_example.tdms
#include "engine/Tdms.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace crds::tdms;

int main(int argc, char **argv)
{
    const std::string path = argc > 1 ? argv[1] : "crds_example.tdms";
    Writer w;
    std::string err;
    if (!w.open(path, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    w.setFileProperty("title", std::string("CRDS TDMS 示例"));
    w.setFileProperty("cavity_length_m", 0.5);
    w.setFileProperty("averages", int32_t(10));
    w.setFileProperty("start", Timestamp::fromUnixMs(1764547200000LL));  // 2025-12-01 00:00:00 UTC
    w.setGroupProperty("raw", "description", std::string("原始衰荡波形"));
    w.setWaveformProperties("raw", "signal", Timestamp::fromUnixMs(1764547200000LL), 1e-7, 0.0, 1000);
    w.setChannelProperty("raw", "signal", "unit_string", std::string("V"));

    // 3 段，每段：signal 1000 点 float = (k+1)·exp(−i/330)，codes 1000 点 int16 = i%200 − 100
    std::vector<float> sig(1000);
    std::vector<int16_t> codes(1000);
    for (int k = 0; k < 3; ++k) {
        for (int i = 0; i < 1000; ++i) {
            sig[static_cast<size_t>(i)] = static_cast<float>((k + 1) * std::exp(-i / 330.0));
            codes[static_cast<size_t>(i)] = static_cast<int16_t>(i % 200 - 100);
        }
        if (!w.writeSegment({{"raw", "signal", DataType::Float, sig.data(), sig.size()},
                             {"adc", "codes", DataType::I16, codes.data(), codes.size()}},
                            &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
    }
    w.close();
    std::printf("已写入 %s（%llu 段）\n", path.c_str(), static_cast<unsigned long long>(w.segmentCount()));
    return 0;
}
