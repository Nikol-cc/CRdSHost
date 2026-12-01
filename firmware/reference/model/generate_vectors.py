"""Generate deterministic CRDS vectors and bit-accurate FPGA references.

The parameterization and Nelder-Mead decision tree match the MATLAB model:
    p = [log(amplitude), log(tau_us), baseline]
    y = exp(p[0]) * exp(-t_us / exp(p[1])) + p[2]

The RTL replaces double precision and tolerance termination by Q12.20,
an exponential LUT, truncating integer arithmetic, and a fixed iteration count.
"""

from __future__ import annotations

import csv
import math
from pathlib import Path

import numpy as np


ROOT = Path(__file__).resolve().parents[1]
VECTORS = ROOT / "vectors"

SEED = 20260902
WAVELENGTH_NM = np.array([1649.90, 1650.00, 1650.10], dtype=np.float64)
TRUE_LAMBDA_CM = np.array([0.15, 0.60, 0.25], dtype=np.float64) * 1e-6
N_REPEAT = 10
N_SAMPLE = 1200
T_END_US = 160.0
TAU0_US = 50.0
C_MPS = 299_792_458.0
NM_ITERATIONS = 160

Q = 20
ONE = 1 << Q
LUT_INTERVALS = 4096
LUT_X_MIN = -8.0
LUT_X_MAX = 5.0
LUT_X_MIN_Q = round(LUT_X_MIN * ONE)
LUT_X_RANGE_Q = round((LUT_X_MAX - LUT_X_MIN) * ONE)
TIME_STEP_Q = round((T_END_US / (N_SAMPLE - 1)) * ONE)
ZERO_DELTA_Q = round(0.00025 * ONE)


def trunc_div(a: int, b: int) -> int:
    """Signed division truncated toward zero, matching SystemVerilog."""
    if b == 0:
        raise ZeroDivisionError
    sign = -1 if (a < 0) ^ (b < 0) else 1
    return sign * (abs(a) // abs(b))


def q20(value: float) -> int:
    return int(round(value * ONE))


def build_exp_lut() -> np.ndarray:
    x = np.linspace(LUT_X_MIN, LUT_X_MAX, LUT_INTERVALS + 1)
    return np.rint(np.exp(x) * ONE).astype(np.int64)


EXP_LUT = build_exp_lut()


def exp_lookup_q(x_q: int) -> int:
    if x_q <= LUT_X_MIN_Q:
        return int(EXP_LUT[0])
    if x_q >= LUT_X_MIN_Q + LUT_X_RANGE_Q:
        return int(EXP_LUT[-1])
    scaled = (x_q - LUT_X_MIN_Q) * LUT_INTERVALS
    addr = scaled // LUT_X_RANGE_Q
    remainder = scaled - addr * LUT_X_RANGE_Q
    y0 = int(EXP_LUT[addr])
    y1 = int(EXP_LUT[addr + 1])
    return y0 + trunc_div((y1 - y0) * remainder, LUT_X_RANGE_Q)


TIME_Q = np.arange(N_SAMPLE, dtype=np.int64) * TIME_STEP_Q


def fixed_objective(p: list[int], signal_q: np.ndarray) -> int:
    model_q = fixed_curve_q20(p)
    residual = signal_q.astype(np.int64) - model_q.astype(np.int64)
    return int(np.sum(residual * residual, dtype=np.int64))


def fixed_curve_q20(p: list[int]) -> np.ndarray:
    """Return the same 1200 fitted samples emitted by crds_curve_generator.v."""
    amp_q = exp_lookup_q(p[0])
    tau_q = max(exp_lookup_q(p[1]), 1)
    # All time values are nonnegative, so this division is exact floor before negation.
    decay_arg_q = -((TIME_Q << Q) // tau_q)
    clipped = np.clip(decay_arg_q, LUT_X_MIN_Q, LUT_X_MIN_Q + LUT_X_RANGE_Q)
    scaled = (clipped - LUT_X_MIN_Q) * LUT_INTERVALS
    addr = scaled // LUT_X_RANGE_Q
    addr = np.minimum(addr, LUT_INTERVALS - 1)
    remainder = scaled - addr * LUT_X_RANGE_Q
    y0 = EXP_LUT[addr]
    y1 = EXP_LUT[addr + 1]
    decay_q = y0 + ((y1 - y0) * remainder) // LUT_X_RANGE_Q
    model_q = p[2] + ((amp_q * decay_q) >> Q)
    return model_q.astype(np.int64)


def initial_simplex_fixed(p0: list[int]) -> list[list[int]]:
    simplex = [p0.copy() for _ in range(4)]
    for j in range(3):
        if p0[j] != 0:
            simplex[j + 1][j] = p0[j] + trunc_div(p0[j], 20)
        else:
            simplex[j + 1][j] = ZERO_DELTA_Q
    return simplex


def fixed_nelder_mead(signal_q: np.ndarray, p0: list[int]) -> tuple[list[int], int]:
    x = initial_simplex_fixed(p0)
    f = [fixed_objective(v, signal_q) for v in x]

    for _ in range(NM_ITERATIONS):
        # Exact four-input sorting network used by the Verilog controller.
        for a, b in ((0, 1), (2, 3), (0, 2), (1, 3), (1, 2)):
            if f[a] > f[b]:
                f[a], f[b] = f[b], f[a]
                x[a], x[b] = x[b], x[a]
        centroid = [trunc_div(x[0][j] + x[1][j] + x[2][j], 3) for j in range(3)]
        xr = [2 * centroid[j] - x[3][j] for j in range(3)]
        fr = fixed_objective(xr, signal_q)

        if fr < f[0]:
            xe = [centroid[j] + 2 * (xr[j] - centroid[j]) for j in range(3)]
            fe = fixed_objective(xe, signal_q)
            if fe < fr:
                x[3], f[3] = xe, fe
            else:
                x[3], f[3] = xr, fr
        elif fr < f[2]:
            x[3], f[3] = xr, fr
        elif fr < f[3]:
            xc = [centroid[j] + trunc_div(xr[j] - centroid[j], 2) for j in range(3)]
            fc = fixed_objective(xc, signal_q)
            if fc <= fr:
                x[3], f[3] = xc, fc
            else:
                for i in range(1, 4):
                    x[i] = [x[0][j] + trunc_div(x[i][j] - x[0][j], 2) for j in range(3)]
                    f[i] = fixed_objective(x[i], signal_q)
        else:
            xc = [centroid[j] + trunc_div(x[3][j] - centroid[j], 2) for j in range(3)]
            fc = fixed_objective(xc, signal_q)
            if fc < f[3]:
                x[3], f[3] = xc, fc
            else:
                for i in range(1, 4):
                    x[i] = [x[0][j] + trunc_div(x[i][j] - x[0][j], 2) for j in range(3)]
                    f[i] = fixed_objective(x[i], signal_q)

    for a, b in ((0, 1), (2, 3), (0, 2), (1, 3), (1, 2)):
        if f[a] > f[b]:
            f[a], f[b] = f[b], f[a]
            x[a], x[b] = x[b], x[a]
    return x[0], f[0]


def float_objective(p: np.ndarray, signal: np.ndarray, time_us: np.ndarray) -> float:
    model = math.exp(float(p[0])) * np.exp(-time_us / math.exp(float(p[1]))) + p[2]
    residual = signal - model
    return float(np.dot(residual, residual))


def initial_simplex_float(p0: np.ndarray) -> list[np.ndarray]:
    simplex = [p0.copy() for _ in range(4)]
    for j in range(3):
        simplex[j + 1][j] = p0[j] * 1.05 if p0[j] != 0 else 0.00025
    return simplex


def float_nelder_mead(signal: np.ndarray, time_us: np.ndarray, p0: np.ndarray) -> tuple[np.ndarray, float]:
    x = initial_simplex_float(p0)
    f = [float_objective(v, signal, time_us) for v in x]
    for _ in range(NM_ITERATIONS):
        order = np.argsort(f, kind="stable")
        x = [x[int(i)] for i in order]
        f = [f[int(i)] for i in order]
        centroid = (x[0] + x[1] + x[2]) / 3.0
        xr = 2.0 * centroid - x[3]
        fr = float_objective(xr, signal, time_us)
        if fr < f[0]:
            xe = centroid + 2.0 * (xr - centroid)
            fe = float_objective(xe, signal, time_us)
            x[3], f[3] = (xe, fe) if fe < fr else (xr, fr)
        elif fr < f[2]:
            x[3], f[3] = xr, fr
        elif fr < f[3]:
            xc = centroid + 0.5 * (xr - centroid)
            fc = float_objective(xc, signal, time_us)
            if fc <= fr:
                x[3], f[3] = xc, fc
            else:
                for i in range(1, 4):
                    x[i] = x[0] + 0.5 * (x[i] - x[0])
                    f[i] = float_objective(x[i], signal, time_us)
        else:
            xc = centroid + 0.5 * (x[3] - centroid)
            fc = float_objective(xc, signal, time_us)
            if fc < f[3]:
                x[3], f[3] = xc, fc
            else:
                for i in range(1, 4):
                    x[i] = x[0] + 0.5 * (x[i] - x[0])
                    f[i] = float_objective(x[i], signal, time_us)
    best = int(np.argmin(f))
    return x[best], f[best]


def lambda_cm_from_tau_us(tau_us: float) -> float:
    return (1.0e6 / tau_us - 1.0e6 / TAU0_US) / (C_MPS * 100.0)


def lambda_nano_fixed(tau_q: int) -> int:
    # rate is s^-1 in Q16; all constants mirror crds_lambda_calc.sv.
    rate_q16 = trunc_div(1_000_000 * (1 << 36), tau_q)
    rate0_q16 = round((1.0e6 / TAU0_US) * (1 << 16))
    return trunc_div((rate_q16 - rate0_q16) * 1_000_000_000, 29_979_245_800 * (1 << 16))


def write_hex(path: Path, values: list[int] | np.ndarray, bits: int = 32) -> None:
    mask = (1 << bits) - 1
    width = bits // 4
    with path.open("w", encoding="ascii", newline="\n") as f:
        for value in values:
            f.write(f"{int(value) & mask:0{width}x}\n")


def main() -> None:
    VECTORS.mkdir(parents=True, exist_ok=True)
    rng = np.random.Generator(np.random.MT19937(SEED))
    time_us = np.linspace(0.0, T_END_US, N_SAMPLE)
    tau0_s = TAU0_US * 1e-6
    tau_true_us = 1.0e6 / (1.0 / tau0_s + C_MPS * TRUE_LAMBDA_CM * 100.0)

    signals: list[np.ndarray] = []
    records: list[dict[str, float | int]] = []
    init_params_q: list[int] = []
    expected_log_tau_q: list[int] = []
    expected_best_params_q: list[int] = []
    expected_lambda_nano: list[int] = []

    trace_id = 0
    for w, wavelength in enumerate(WAVELENGTH_NM):
        for repeat in range(N_REPEAT):
            generated_tau = tau_true_us[w] * (1.0 + 0.018 * rng.standard_normal())
            amplitude = 1.0 * (1.0 + 0.025 * rng.standard_normal())
            baseline = 0.015 + 0.002 * rng.standard_normal()
            signal = amplitude * np.exp(-time_us / generated_tau) + baseline
            signal += 0.008 * rng.standard_normal(N_SAMPLE)
            signal_q = np.rint(signal * ONE).astype(np.int64)
            signals.append(signal_q)

            tail_count = max(20, round(0.12 * N_SAMPLE))
            baseline0 = float(np.median(signal[-tail_count:]))
            amplitude0 = max(float(signal[0] - baseline0), np.finfo(float).eps)
            p0 = np.array([math.log(amplitude0), math.log(TAU0_US), baseline0])
            p0_q = [q20(float(v)) for v in p0]
            init_params_q.extend(p0_q)

            p_float, _ = float_nelder_mead(signal, time_us, p0)
            p_fixed, _ = fixed_nelder_mead(signal_q, p0_q)
            tau_float = math.exp(float(p_float[1]))
            tau_fixed_q = exp_lookup_q(p_fixed[1])
            tau_fixed = tau_fixed_q / ONE
            lambda_float = lambda_cm_from_tau_us(tau_float)
            lambda_fixed_nano = lambda_nano_fixed(tau_fixed_q)
            lambda_fixed = lambda_fixed_nano * 1e-9

            expected_log_tau_q.append(p_fixed[1])
            expected_best_params_q.extend(p_fixed)
            expected_lambda_nano.append(lambda_fixed_nano)
            records.append({
                "trace_id": trace_id,
                "wavelength_index": w,
                "wavelength_nm": wavelength,
                "repeat": repeat + 1,
                "generated_tau_us": generated_tau,
                "float_tau_us": tau_float,
                "fixed_tau_us": tau_fixed,
                "tau_fixed_minus_float_ns": (tau_fixed - tau_float) * 1000.0,
                "true_lambda_cm_inv": TRUE_LAMBDA_CM[w],
                "float_lambda_cm_inv": lambda_float,
                "fixed_lambda_cm_inv": lambda_fixed,
                "lambda_fixed_minus_float_cm_inv": lambda_fixed - lambda_float,
                "p0_log_amp_q20": p0_q[0],
                "p0_log_tau_q20": p0_q[1],
                "p0_baseline_q20": p0_q[2],
                "best_log_tau_q20": p_fixed[1],
                "lambda_nano_cm_inv": lambda_fixed_nano,
            })
            trace_id += 1

    # Use .mem instead of .hex: some managed Windows endpoints transparently
    # encrypt .hex files, which makes them unreadable to HDL $readmemh.
    # The final exp(5) endpoint is a constant in RTL, leaving a power-of-two
    # 4096-word ROM that maps cleanly to FPGA embedded RAM.
    write_hex(VECTORS / "exp_lut_q20.mem", EXP_LUT[:-1])
    write_hex(VECTORS / "samples_q20.mem", np.concatenate(signals))
    write_hex(VECTORS / "init_params_q20.mem", init_params_q)
    write_hex(VECTORS / "expected_log_tau_q20.mem", expected_log_tau_q)
    write_hex(VECTORS / "expected_best_params_q20.mem", expected_best_params_q)
    write_hex(VECTORS / "expected_lambda_nano.mem", expected_lambda_nano, bits=64)

    with (VECTORS / "trace_results.csv").open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)

    first_p = expected_best_params_q[:3]
    first_fit_q = fixed_curve_q20(first_p)
    write_hex(VECTORS / "expected_curve_trace0_q20.mem", first_fit_q)
    with (VECTORS / "fpga_decay_trace0.csv").open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["sample_index", "time_us", "input_q20", "input_intensity",
                         "fpga_fit_q20", "fpga_fit_intensity", "residual"])
        for sample_index in range(N_SAMPLE):
            input_q = int(signals[0][sample_index])
            fit_q = int(first_fit_q[sample_index])
            writer.writerow([
                sample_index, time_us[sample_index], input_q, input_q / ONE,
                fit_q, fit_q / ONE, (input_q - fit_q) / ONE,
            ])

    summary_rows = []
    for w, wavelength in enumerate(WAVELENGTH_NM):
        rows = records[w * N_REPEAT:(w + 1) * N_REPEAT]
        lf = np.array([float(r["float_lambda_cm_inv"]) for r in rows])
        lq = np.array([float(r["fixed_lambda_cm_inv"]) for r in rows])
        tf = np.array([float(r["float_tau_us"]) for r in rows])
        tq = np.array([float(r["fixed_tau_us"]) for r in rows])
        summary_rows.append({
            "wavelength_nm": wavelength,
            "true_lambda_cm_inv": TRUE_LAMBDA_CM[w],
            "mean_float_lambda_cm_inv": float(np.mean(lf)),
            "mean_fixed_lambda_cm_inv": float(np.mean(lq)),
            "fixed_minus_float_lambda_cm_inv": float(np.mean(lq) - np.mean(lf)),
            "mean_float_tau_us": float(np.mean(tf)),
            "mean_fixed_tau_us": float(np.mean(tq)),
            "max_abs_tau_fixed_minus_float_ns": float(np.max(np.abs(tq - tf)) * 1000.0),
        })
    with (VECTORS / "wavelength_summary.csv").open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(summary_rows[0]))
        writer.writeheader()
        writer.writerows(summary_rows)

    try:
        import matplotlib.pyplot as plt

        x = np.array([float(r["wavelength_nm"]) for r in summary_rows])
        truth = np.array([float(r["true_lambda_cm_inv"]) for r in summary_rows])
        float_mean = np.array([float(r["mean_float_lambda_cm_inv"]) for r in summary_rows])
        fixed_mean = np.array([float(r["mean_fixed_lambda_cm_inv"]) for r in summary_rows])
        fig, ax = plt.subplots(figsize=(8.2, 5.2), dpi=150)
        ax.plot(x, truth, "--s", label="simulation truth", linewidth=1.5)
        ax.plot(x, float_mean, "-o", label="double Nelder-Mead", linewidth=1.8)
        ax.plot(x, fixed_mean, "-^", label="FPGA Q12.20", linewidth=1.8)
        ax.set_xlabel("Wavelength / nm")
        ax.set_ylabel("Lambda / cm$^{-1}$")
        ax.set_title("CRDS lambda curve: double versus FPGA fixed point")
        ax.grid(True, alpha=0.35)
        ax.legend()
        fig.tight_layout()
        fig.savefig(VECTORS / "lambda_curve_fixed_vs_float.png")
        plt.close(fig)

        fig, ax = plt.subplots(figsize=(8.4, 5.2), dpi=150)
        ax.plot(time_us, signals[0] / ONE, color="#9aa5b1", linewidth=0.65,
                label="preset input samples")
        ax.plot(time_us, first_fit_q / ONE, color="#1261a0", linewidth=2.0,
                label="FPGA Q12.20 fitted decay")
        ax.set_xlabel("Time / us")
        ax.set_ylabel("Intensity / a.u.")
        ax.set_title("FPGA fitted ring-down curve: 1649.90 nm, trace 1")
        ax.grid(True, alpha=0.3)
        ax.legend()
        fig.tight_layout()
        fig.savefig(VECTORS / "fpga_decay_trace0.png")
        plt.close(fig)
    except ImportError:
        print("matplotlib not installed; skipped lambda curve PNG")

    print(f"Generated {len(records)} traces in {VECTORS}")
    for row in summary_rows:
        print(
            f"{row['wavelength_nm']:.2f} nm: fixed lambda="
            f"{row['mean_fixed_lambda_cm_inv']:.9e} cm^-1, "
            f"fixed-float={row['fixed_minus_float_lambda_cm_inv']:.3e} cm^-1"
        )


if __name__ == "__main__":
    main()
