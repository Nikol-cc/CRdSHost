#!/usr/bin/env python3
"""用 npTDMS 打开 crds_tdms_example 写出的文件，核对结构、属性和数值。

用法：
    pip install npTDMS
    crds_tdms_example crds_example.tdms
    python3 tools/tdms_check.py crds_example.tdms
全部一致时最后一行打印 OK。
"""
import math
import sys

from nptdms import TdmsFile


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "crds_example.tdms"
    f = TdmsFile.read(path)
    assert f.properties["title"] == "CRDS TDMS 示例", f.properties["title"]
    assert abs(f.properties["cavity_length_m"] - 0.5) < 1e-12
    assert int(f.properties["averages"]) == 10

    raw = f["raw"]
    assert raw.properties["description"] == "原始衰荡波形"
    sig = raw["signal"]
    assert abs(sig.properties["wf_increment"] - 1e-7) < 1e-18
    assert int(sig.properties["wf_samples"]) == 1000
    assert sig.properties["unit_string"] == "V"
    data = sig[:]
    assert len(data) == 3000, len(data)
    for k in range(3):
        for i in (0, 1, 500, 999):
            expected = (k + 1) * math.exp(-i / 330.0)
            got = float(data[k * 1000 + i])
            assert abs(got - expected) <= 1e-6 * max(1.0, abs(expected)), (k, i, got, expected)

    codes = f["adc"]["codes"][:]
    assert len(codes) == 3000, len(codes)
    for n in (0, 150, 999, 1000, 2999):
        assert int(codes[n]) == (n % 1000) % 200 - 100, (n, codes[n])

    print("start =", f.properties["start"])
    print("OK", path, "：组", [g.name for g in f.groups()])


if __name__ == "__main__":
    main()
