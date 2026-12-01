# Ryzen CPPC Inspector V0

**Read-only diagnostic utility** for AMD Ryzen Family 17h–1Ah on Windows x64.

V0 does not write any MSR, does not change CPPC requests, does not alter power plans, and does not modify BIOS/SMU settings. It reads these MSRs on each logical processor:

- `0xC00102B0` — CPPC_CAP1
- `0xC00102B1` — CPPC_ENABLE
- `0xC00102B3` — CPPC_REQ

It also records Windows processor-group / logical-processor identity and CPUID `0x8000001E` topology fields. The AMD Node ID is recorded as reported; **it is not automatically labelled as a CCD**, because that mapping must be validated on the target platform.

## Files / dependencies

The program expects this layout:

```text
Ryzen_CPPC_Inspector_V0\
  RyzenCppcInspector.exe
  PawnIOLib.dll
  modules\
    AMDFamily17.bin
```

Install PawnIO using its official installer. Obtain `PawnIOLib.dll` from that installation and copy it beside the executable.

Obtain `AMDFamily17.bin` from the official PawnIO.Modules project/release:
https://github.com/namazso/PawnIO.Modules

Use a module signed for the installed PawnIO driver. Do not use random driver packages or unsigned modules. The module is loaded into PawnIO at runtime; it is not installed as a Windows driver by this utility.

## Build

Requirements: Visual Studio 2022 (Desktop development with C++), Windows SDK, x64 Native Tools Command Prompt.

Run `build.bat`. It creates `build\RyzenCppcInspector.exe`.

## Run

1. Install PawnIO and reboot if its installer requests it.
2. Put `PawnIOLib.dll` and `modules\AMDFamily17.bin` in the layout above.
3. Run `RyzenCppcInspector.exe` (Administrator is recommended if PawnIO access is restricted).
4. Send back `cppc_report.csv` and the console output.

## Output interpretation

- `highest`, `nominal`, `lowest_nonlinear`, `lowest` are the four 8-bit fields in CPPC_CAP1 (bits 7:0, 15:8, 23:16, 31:24 respectively).
- `max_perf`, `min_perf`, `desired_perf`, `epp` are the four 8-bit fields in CPPC_REQ.
- `windows_physical_core` and `smt_index` come from Windows processor topology.
- `amd_core_id`, `amd_threads_per_core`, `amd_node_id`, `apic_id` come from CPUID `0x8000001E`.
- `cap1_read_ok`, `enable_read_ok`, `req_read_ok` indicate whether each read succeeded.

V0 intentionally does **not** infer MHz from CPPC values and does **not** claim that AMD Node ID equals CCD ID. We will validate those relationships from the collected data before designing V1.

## Safety

This program contains no MSR write call and no `ioctl_write_msr` invocation. It does not perform stress testing. If any read fails, it reports the failure and continues to the next logical processor.
