# Repository Guidelines

## Project Structure & Module Organization

This directory contains the CRDS FPGA firmware accompanying the Qt host application. The final Anlogic project is `TD_PRO/formal_project/CRDS_FORMAL.al`, targeting `crds_adc16_stream_top` on PH1A90SBG484. Production RTL is in `TD_PRO/SRC/rtl/`, testbenches in `TD_PRO/SRC/tb/`, constraints in `TD_PRO/SRC/constraint/`, and ROM/reference data in `TD_PRO/vectors/`. `reference/` preserves earlier Python/MATLAB numerical models.

## Build, Test, and Development Commands

Run commands from `firmware/`. Follow `README.md` to update the original absolute workspace paths and local tool locations.

- `powershell -File .\TD_PRO\run_td_adc16_wrapper_check.ps1`: analyze and elaborate the ADC16 top.
- `powershell -File .\TD_PRO\run_td_adc16_gate_check.ps1`: run gate synthesis; this does not establish routed timing closure.
- Run ModelSim with `-c -do <absolute-path>/TD_PRO/run_adc16_wrapper_check.do`: execute five arithmetic, streaming, and parameter testbenches.
- `python reference/model/generate_vectors.py`: regenerate earlier reference vectors; requires NumPy and optionally Matplotlib. It does not update production vectors.

## Coding Style & Naming Conventions

Use Verilog-2001 and four-space indentation. Name modules `crds_*`, testbenches `tb_crds_*`, signals in snake_case, and parameters in uppercase. Preserve signed widths, explicit constant sizes, and unit suffixes such as `_q20`, `_us`, and `_nano_cm_inv`. No shared firmware formatter or lint configuration is supplied.

## Testing Guidelines

Inspect simulator transcripts for `PASS`, `FAIL`, and `ERROR`; exit status alone is insufficient. Add focused testbenches for arithmetic and handshake changes. Explain vector regeneration and numerical tolerance changes. The ADC stream smoke test uses one fitting iteration; validate accuracy separately for the production iteration count. No coverage threshold is defined. Historical timing reports establish only the recorded run's behavior.

## Commit & Pull Request Guidelines

Follow the parent repository's collaboration rules. Use `type(scope): 中文说明`, for example `fix(firmware): 修正采样握手`. PRs should identify affected modules, interface or unit changes, tools, commands, and results. Update interface documentation when behavior changes. Exclude generated simulator libraries, incidental logs, vendor tools, and licenses. Do not describe this snapshot as hardware accepted or timing closed without fresh evidence.
