// Ryzen CPPC Inspector V0 - read-only diagnostic utility
// Copyright (c) OpenAI. No MSR writes are performed by this program.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <powrprof.h>
#include <intrin.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <sstream>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <algorithm>

#pragma comment(lib, "PowrProf.lib")

using pio_version_t = HRESULT (WINAPI*)(PULONG);
using pio_open_t    = HRESULT (WINAPI*)(PHANDLE);
using pio_load_t    = HRESULT (WINAPI*)(HANDLE, const UCHAR*, SIZE_T);
using pio_exec_t    = HRESULT (WINAPI*)(HANDLE, PCSTR, const ULONG64*, SIZE_T, ULONG64*, SIZE_T, PSIZE_T);
using pio_close_t   = HRESULT (WINAPI*)(HANDLE);

static constexpr uint32_t MSR_CPPC_CAP1 = 0xC00102B0;
static constexpr uint32_t MSR_CPPC_EN   = 0xC00102B1;
static constexpr uint32_t MSR_CPPC_REQ  = 0xC00102B3;

struct LogicalCpu {
    WORD group{};
    BYTE lp{};
    int physicalCore{-1};
    int smtIndex{-1};
    uint32_t apicId{};
    uint32_t amdCoreId{};
    uint32_t amdThreadsPerCore{};
    uint32_t amdNodeId{};
};

struct Pio {
    HMODULE dll{};
    HANDLE handle{};
    pio_version_t version{};
    pio_open_t open{};
    pio_load_t load{};
    pio_exec_t exec{};
    pio_close_t close{};

    ~Pio() {
        if (handle && close) close(handle);
        if (dll) FreeLibrary(dll);
    }

    bool init(const std::wstring& dllPath, const std::wstring& modulePath) {
        dll = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) {
            std::wcerr << L"ERROR: Cannot load PawnIOLib.dll: " << GetLastError() << L"\n";
            return false;
        }
        version = reinterpret_cast<pio_version_t>(GetProcAddress(dll, "pawnio_version"));
        open = reinterpret_cast<pio_open_t>(GetProcAddress(dll, "pawnio_open"));
        load = reinterpret_cast<pio_load_t>(GetProcAddress(dll, "pawnio_load"));
        exec = reinterpret_cast<pio_exec_t>(GetProcAddress(dll, "pawnio_execute"));
        close = reinterpret_cast<pio_close_t>(GetProcAddress(dll, "pawnio_close"));
        if (!open || !load || !exec || !close) {
            std::cerr << "ERROR: PawnIOLib.dll is missing required exports.\n";
            return false;
        }

        ULONG ver = 0;
        if (version && SUCCEEDED(version(&ver))) {
            std::cout << "PawnIO version: " << ((ver >> 16) & 0xff) << "."
                      << ((ver >> 8) & 0xff) << "." << (ver & 0xff) << "\n";
        }

        HRESULT hr = open(&handle);
        if (FAILED(hr) || !handle) {
            std::cerr << "ERROR: Cannot open PawnIO device. Is PawnIO installed and its driver running?\n";
            return false;
        }

        std::ifstream f(modulePath, std::ios::binary);
        if (!f) {
            std::cerr << "ERROR: Cannot open AMDFamily17.bin: " << std::filesystem::path(modulePath).string() << "\n";
            return false;
        }
        std::vector<UCHAR> blob((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (blob.empty() || blob.size() >= (4u << 20)) {
            std::cerr << "ERROR: Module file is empty or unexpectedly large.\n";
            return false;
        }
        hr = load(handle, blob.data(), blob.size());
        if (FAILED(hr)) {
            std::cerr << "ERROR: PawnIO rejected AMDFamily17.bin (HRESULT 0x"
                      << std::hex << static_cast<unsigned long>(hr) << std::dec << ").\n";
            std::cerr << "Use an official, PawnIO-signed module compatible with your installed driver.\n";
            return false;
        }
        return true;
    }

    bool readMsr(uint32_t msr, uint64_t& value) {
        ULONG64 in = msr, out = 0;
        SIZE_T returned = 0;
        HRESULT hr = exec(handle, "ioctl_read_msr", &in, 1, &out, 1, &returned);
        if (FAILED(hr) || returned < 1) return false;
        value = out;
        return true;
    }
};

static std::wstring exeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    auto p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
}

static bool cpuVendorAndFamily(std::string& vendor, unsigned& family, unsigned& model) {
    int r[4]{};
    __cpuid(r, 0);
    char v[13]{};
    memcpy(v, &r[1], 4); memcpy(v + 4, &r[3], 4); memcpy(v + 8, &r[2], 4);
    vendor = v;
    __cpuidex(r, 1, 0);
    unsigned baseFamily = (r[0] >> 8) & 0xf;
    unsigned extFamily = (r[0] >> 20) & 0xff;
    family = baseFamily == 0xf ? baseFamily + extFamily : baseFamily;
    unsigned baseModel = (r[0] >> 4) & 0xf;
    unsigned extModel = (r[0] >> 16) & 0xf;
    model = (baseFamily == 0x6 || baseFamily == 0xf) ? (extModel << 4) | baseModel : baseModel;
    return true;
}

static std::vector<LogicalCpu> enumerateCpus() {
    std::vector<LogicalCpu> cpus;
    WORD groups = GetActiveProcessorGroupCount();
    for (WORD g = 0; g < groups; ++g) {
        DWORD n = GetActiveProcessorCount(g);
        for (DWORD lp = 0; lp < n; ++lp) {
            LogicalCpu c;
            c.group = g; c.lp = static_cast<BYTE>(lp);
            cpus.push_back(c);
        }
    }

    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !bytes) return cpus;
    std::vector<BYTE> buffer(bytes);
    auto* p = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data());
    if (!GetLogicalProcessorInformationEx(RelationAll, p, &bytes)) return cpus;

    int coreId = 0;
    BYTE smtOrdinal[64]{};
    BYTE groupOrdinal[64]{};
    BYTE smtByGroup[64][64]{};
    for (DWORD off = 0; off < bytes;) {
        auto* item = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + off);
        if (item->Relationship == RelationProcessorCore) {
            const auto& pr = item->Processor;
            for (WORD m = 0; m < pr.GroupCount; ++m) {
                const auto& gm = pr.GroupMask[m];
                KAFFINITY mask = gm.Mask;
                int thread = 0;
                while (mask) {
                    unsigned long bitIndex = 0;
                    _BitScanForward64(&bitIndex, static_cast<unsigned __int64>(mask));
                    unsigned bit = static_cast<unsigned>(bitIndex);
                    mask &= (mask - 1);
                    for (auto& c : cpus) {
                        if (c.group == gm.Group && c.lp == bit) {
                            c.physicalCore = coreId;
                            c.smtIndex = thread;
                        }
                    }
                    ++thread;
                }
            }
            ++coreId;
        }
        off += item->Size;
    }
    return cpus;
}

static bool pinToCpu(const LogicalCpu& c, GROUP_AFFINITY& old) {
    GROUP_AFFINITY target{};
    target.Group = c.group;
    target.Mask = static_cast<KAFFINITY>(1) << c.lp;
    if (!SetThreadGroupAffinity(GetCurrentThread(), &target, &old)) return false;
    SwitchToThread();
    return true;
}

static bool cpuidOnCurrent(unsigned leaf, unsigned subleaf, int out[4]) {
    __cpuidex(out, static_cast<int>(leaf), static_cast<int>(subleaf));
    return true;
}

static void collectAmdTopology(LogicalCpu& c) {
    int r[4]{};
    cpuidOnCurrent(0x80000000, 0, r);
    if (static_cast<unsigned>(r[0]) < 0x8000001e) return;
    cpuidOnCurrent(0x8000001e, 0, r);
    c.apicId = static_cast<uint32_t>(r[0]);
    c.amdCoreId = static_cast<uint32_t>(r[1]) & 0xff;
    c.amdThreadsPerCore = ((static_cast<uint32_t>(r[1]) >> 8) & 0xff) + 1;
    c.amdNodeId = static_cast<uint32_t>(r[2]) & 0xff;
}

static std::string hex64(uint64_t v) {
    std::ostringstream s; s << "0x" << std::uppercase << std::hex << std::setw(16) << std::setfill('0') << v; return s.str();
}

static std::string csvEscape(const std::string& s) {
    std::string o = "\"";
    for (char c : s) { if (c == '"') o += "\"\""; else o += c; }
    return o + "\"";
}

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    std::string vendor;
    unsigned family = 0, model = 0;
    cpuVendorAndFamily(vendor, family, model);
    std::cout << "Ryzen CPPC Inspector V0 (READ ONLY)\n";
    std::cout << "====================================\n";
    std::cout << "CPU vendor: " << vendor << "\n";
    std::cout << "Family: 0x" << std::hex << family << "  Model: 0x" << model << std::dec << "\n";
    if (vendor != "AuthenticAMD" || family < 0x17 || family > 0x1a) {
        std::cerr << "ERROR: This V0 build requires AMD Family 17h-1Ah.\n";
        return 2;
    }

    auto cpus = enumerateCpus();
    std::cout << "Logical processors: " << cpus.size() << "\n";
    if (cpus.empty()) return 3;

    auto dir = exeDir();
    std::wstring dllPath = dir + L"\\PawnIOLib.dll";
    std::wstring modulePath = dir + L"\\modules\\AMDFamily17.bin";
    Pio pio;
    if (!pio.init(dllPath, modulePath)) {
        std::cerr << "\nSetup expected:\n  " << std::string(dir.begin(), dir.end())
                  << "\\PawnIOLib.dll\n  modules\\AMDFamily17.bin\n";
        return 4;
    }

    std::ofstream csv(dir + L"\\cppc_report.csv", std::ios::binary);
    if (!csv) {
        std::cerr << "ERROR: Cannot create cppc_report.csv in application folder.\n";
        return 5;
    }
    csv << "group,logical_processor,windows_physical_core,smt_index,apic_id,amd_core_id,amd_threads_per_core,amd_node_id,"
           "cppc_cap1,highest,nominal,lowest_nonlinear,lowest,cppc_enable,cppc_req,max_perf,min_perf,desired_perf,epp,"
           "cap1_read_ok,enable_read_ok,req_read_ok\n";

    int okCap = 0, okEnable = 0, okReq = 0;
    for (auto& c : cpus) {
        GROUP_AFFINITY old{};
        if (!pinToCpu(c, old)) {
            std::cerr << "WARN: Cannot set affinity for group " << c.group << " LP " << unsigned(c.lp) << "\n";
            continue;
        }
        collectAmdTopology(c);
        uint64_t cap = 0, en = 0, req = 0;
        bool capOk = pio.readMsr(MSR_CPPC_CAP1, cap);
        bool enOk = pio.readMsr(MSR_CPPC_EN, en);
        bool reqOk = pio.readMsr(MSR_CPPC_REQ, req);
        SetThreadGroupAffinity(GetCurrentThread(), &old, nullptr);

        okCap += capOk; okEnable += enOk; okReq += reqOk;
        // CPPC_CAP1 layout: Highest[7:0], Nominal[15:8],
        // LowestNonlinear[23:16], Lowest[31:24].
        unsigned highest = cap & 0xff;
        unsigned nominal = (cap >> 8) & 0xff;
        unsigned nonlinear = (cap >> 16) & 0xff;
        unsigned lowest = (cap >> 24) & 0xff;
        unsigned maxPerf = req & 0xff;
        unsigned minPerf = (req >> 8) & 0xff;
        unsigned desired = (req >> 16) & 0xff;
        unsigned epp = (req >> 24) & 0xff;

        std::cout << "G" << c.group << ":LP" << unsigned(c.lp)
                  << " Core=" << c.physicalCore << " SMT=" << c.smtIndex
                  << " Node=" << c.amdNodeId << " APIC=" << c.apicId << " | ";
        if (capOk) std::cout << "CAP lowest/nonlinear/nominal/highest="
                             << lowest << "/" << nonlinear << "/" << nominal << "/" << highest;
        else std::cout << "CAP=READ_ERROR";
        if (enOk) std::cout << " CPPC_EN=" << (en & 1);
        else std::cout << " CPPC_EN=READ_ERROR";
        if (reqOk) std::cout << " REQ max/min/des/epp=" << maxPerf << "/" << minPerf << "/" << desired << "/" << epp;
        else std::cout << " REQ=READ_ERROR";
        std::cout << "\n";

        csv << c.group << "," << unsigned(c.lp) << "," << c.physicalCore << "," << c.smtIndex << ","
            << c.apicId << "," << c.amdCoreId << "," << c.amdThreadsPerCore << "," << c.amdNodeId << ","
            << (capOk ? csvEscape(hex64(cap)) : "") << ","
            << (capOk ? std::to_string(highest) : "") << ","
            << (capOk ? std::to_string(nominal) : "") << ","
            << (capOk ? std::to_string(nonlinear) : "") << ","
            << (capOk ? std::to_string(lowest) : "") << ","
            << (enOk ? csvEscape(hex64(en)) : "") << ","
            << (reqOk ? csvEscape(hex64(req)) : "") << ","
            << (reqOk ? std::to_string(maxPerf) : "") << ","
            << (reqOk ? std::to_string(minPerf) : "") << ","
            << (reqOk ? std::to_string(desired) : "") << ","
            << (reqOk ? std::to_string(epp) : "") << ","
            << capOk << "," << enOk << "," << reqOk << "\n";
    }

    csv.close();
    std::cout << "\nRead success: CAP1 " << okCap << "/" << cpus.size()
              << ", ENABLE " << okEnable << "/" << cpus.size()
              << ", REQ " << okReq << "/" << cpus.size() << "\n";
    std::cout << "CSV written: cppc_report.csv\n";
    std::cout << "No MSR writes were issued. No CPU settings were changed.\n";
    std::cout << "Press Enter to exit...";
    std::cin.get();
    return (okCap == static_cast<int>(cpus.size()) && okEnable == static_cast<int>(cpus.size())
            && okReq == static_cast<int>(cpus.size())) ? 0 : 6;
}
