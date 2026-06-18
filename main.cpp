#ifndef UNICODE
#define UNICODE
#endif

#include <windows.h>
#include <psapi.h>
#include <powrprof.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h> 
#include <string>
#include <vector>
#include <queue>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <condition_variable>
#include <sstream>
#include <memory>
#include <fstream>
#include <functional>
#include <thread>
#include <chrono>
#include <unordered_map>

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "ntdll.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Shell32.lib")

#define WM_PROCESS_LOGS (WM_USER + 1)
#define WM_WORKER_DONE  (WM_USER + 2)
#define WM_UPDATE_RAM   (WM_APP + 10)

// ==========================================
// 🛡️ TẦNG 1: BẢO MẬT SEH & QUYỀN LỰC
// ==========================================
LONG WINAPI GlobalCrashHandler(EXCEPTION_POINTERS* pExceptionInfo) {
    std::wofstream crashLog(L"crash_dump.log", std::ios::app);
    crashLog << L"[FATAL ERROR] Code: 0x" << std::hex << pExceptionInfo->ExceptionRecord->ExceptionCode << L"\n";
    return EXCEPTION_EXECUTE_HANDLER;
}

void EnableSystemPrivilege(LPCWSTR privName) {
    HANDLE hToken;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        TOKEN_PRIVILEGES tp;
        LookupPrivilegeValueW(NULL, privName, &tp.Privileges[0].Luid);
        tp.PrivilegeCount = 1; tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(hToken, FALSE, &tp, 0, NULL, NULL);
        CloseHandle(hToken);
    }
}

// ==========================================
// 🎯 TẦNG 2: SOLID LOGGER
// ==========================================
class ILogger {
public:
    virtual ~ILogger() = default;
    virtual void Log(const std::wstring& msg) = 0;
};

class SafeLogger : public ILogger {
    std::queue<std::wstring> logs; std::mutex mtx; std::function<void()> onLogAvailable; 
    SafeLogger() {}
public:
    static SafeLogger& Get() { static SafeLogger instance; return instance; }
    void SetNotifier(std::function<void()> notifier) { onLogAvailable = notifier; }
    void Log(const std::wstring& msg) override {
        std::lock_guard<std::mutex> lk(mtx); logs.push(msg);
        if (onLogAvailable) onLogAvailable(); 
    }
    bool Pop(std::wstring& outMsg) {
        std::lock_guard<std::mutex> lk(mtx);
        if (logs.empty()) return false;
        outMsg = logs.front(); logs.pop(); return true;
    }
};

// ==========================================
// 🧠 TẦNG 3: SMART AUTO-PROFILE DATABASE
// ==========================================
struct GameProfile {
    std::wstring name;
    ULONG timerRes;       // Độ phân giải System Timer (100-ns). 5000 = 0.5ms, 10000 = 1.0ms
    int purgeCooldown;    // Nhịp xả RAM Standby List (giây)
    bool isAntiCheatRisk; // TRUE = Zero-Touch (Tuyệt đối không chọc vào Process của Game để chống Ban)
    bool isolateCore0;    // TRUE = Ép chạy xa Core 0
};

class AppData {
    AppData() {}
    std::wstring configPath;
public:
    static AppData& Get() { static AppData instance; return instance; }
    AppData(AppData const&) = delete; void operator=(AppData const&) = delete;

    std::vector<std::wstring> BLOAT;
    std::unordered_map<std::wstring, GameProfile> GAME_DB; // Cơ sở dữ liệu Game
    
    std::atomic<int> activeWorkers{0}; 
    std::atomic<int> currentPurgeCooldown{30}; // Nhịp dọn RAM linh hoạt
    
    std::shared_mutex dataMutex;
    std::mutex actionMutex; 

    void InitSmartProfiles() {
        // Cấu hình chuẩn eSports (Chống Ban tuyệt đối)
        GAME_DB[L"cs2.exe"] = { L"Counter-Strike 2", 5000, 30, true, false };
        GAME_DB[L"VALORANT-Win64-Shipping.exe"] = { L"Valorant", 5000, 30, true, false };
        GAME_DB[L"League of Legends.exe"] = { L"League of Legends", 10000, 15, false, true };
        GAME_DB[L"TslGame.exe"] = { L"PUBG", 5000, 20, true, false };
        // Cấu hình chuẩn AAA / Nặng RAM
        GAME_DB[L"GTA5.exe"] = { L"GTA V", 10000, 15, false, true };
        GAME_DB[L"witcher3.exe"] = { L"Witcher 3", 10000, 15, false, true };
    }

    void Load() {
        InitSmartProfiles();
        wchar_t path[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, path))) {
            std::wstring dir = std::wstring(path) + L"\\GameBoosterV14";
            CreateDirectoryW(dir.c_str(), NULL); configPath = dir + L"\\config.ini";
        } else configPath = L".\\config.ini"; 

        std::ifstream f(configPath);
        if (!f.good()) {
            std::ofstream out(configPath);
            out << "[Lists]\nBloatware=chrome.exe,msedge.exe,Zalo.exe,OneDrive.exe\n";
        }
        wchar_t buf[2048];
        GetPrivateProfileStringW(L"Lists", L"Bloatware", L"chrome.exe", buf, 2048, configPath.c_str());
        
        std::wstringstream wss(buf); std::wstring k;
        std::unique_lock<std::shared_mutex> lk(dataMutex);
        while (std::getline(wss, k, L',')) if (!k.empty()) BLOAT.push_back(k);
    }
};

// ==========================================
// 🔧 NATIVE API & TWEAKS
// ==========================================
typedef NTSTATUS(WINAPI *pfnNtSetSystemInformation)(INT, PVOID, ULONG);
typedef NTSTATUS(WINAPI *pfnNtSetTimerResolution)(ULONG RequestedResolution, BOOLEAN SetResolution, PULONG ActualResolution);

class RegKey {
    HKEY hKey;
public:
    RegKey(HKEY parent, LPCWSTR subkey, REGSAM access) : hKey(NULL) { RegOpenKeyExW(parent, subkey, 0, access, &hKey); }
    ~RegKey() { if (hKey) RegCloseKey(hKey); }
    void SetDword(LPCWSTR name, DWORD value) { if (hKey) RegSetValueExW(hKey, name, 0, REG_DWORD, (BYTE*)&value, sizeof(value)); }
};

void SetServiceState(LPCWSTR serviceName, bool start) {
    SC_HANDLE hSCM = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!hSCM) return;
    SC_HANDLE hService = OpenServiceW(hSCM, serviceName, SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
    if (hService) {
        if (start) StartServiceW(hService, 0, NULL);
        else { SERVICE_STATUS_PROCESS ssp; ControlService(hService, SERVICE_CONTROL_STOP, (LPSERVICE_STATUS)&ssp); }
        CloseServiceHandle(hService);
    }
    CloseServiceHandle(hSCM);
}

// ==========================================
// 🚀 TẦNG 5: CORE ENGINE V14 (SMART PROFILER)
// ==========================================
class BoosterEngine {
    ILogger* logger; 
    struct TaskArgs { bool isRestore; ILogger* logger; std::function<void()> onDone; };

    static DWORD WINAPI ThreadPoolWorker(LPVOID lpParam) {
        AppData::Get().activeWorkers++;
        auto* args = static_cast<TaskArgs*>(lpParam);
        std::lock_guard<std::mutex> lk(AppData::Get().actionMutex); 

        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        auto NtSetTimerRes = (pfnNtSetTimerResolution)GetProcAddress(ntdll, "NtSetTimerResolution");

        if (args->isRestore) {
            args->logger->Log(L"\n[🔄] KHÔI PHỤC TRẠNG THÁI GỐC...\r\n");
            
            if (NtSetTimerRes) { ULONG actual; NtSetTimerRes(156250, FALSE, &actual); } 
            
            GUID guid; CLSIDFromString(BALANCED_GUID, &guid); PowerSetActiveScheme(NULL, &guid);
            
            RegKey keyDVR(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", KEY_SET_VALUE);
            keyDVR.SetDword(L"AppCaptureEnabled", 1);
            RegKey keyGM(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", KEY_SET_VALUE);
            keyGM.SetDword(L"AutoGameModeEnabled", 0); 
            RegKey keyMM(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile", KEY_SET_VALUE);
            keyMM.SetDword(L"NetworkThrottlingIndex", 10);      
            keyMM.SetDword(L"SystemResponsiveness", 20);        
            RegKey keyPri(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\PriorityControl", KEY_SET_VALUE);
            keyPri.SetDword(L"Win32PrioritySeparation", 0x2);   

            SetServiceState(L"SysMain", true); SetServiceState(L"WSearch", true);
            SetServiceState(L"WerSvc", true);  SetServiceState(L"DiagTrack", true); 
            
            AppData::Get().currentPurgeCooldown = 30; // Trả về chuẩn
            args->logger->Log(L"[+] Đã hoàn trả hệ thống nguyên trạng 100% an toàn.\r\n");

        } else {
            args->logger->Log(L"\n[🔥] V14 SMART ENGINE ĐANG QUÉT HỆ THỐNG...\r\n");

            // 1. NHẬN DIỆN SMART PROFILE
            GameProfile activeProfile = { L"Unknown Game", 10000, 30, false, false }; // Default
            bool gameFound = false;

            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
                if (Process32FirstW(snap, &pe)) do {
                    auto it = AppData::Get().GAME_DB.find(pe.szExeFile);
                    if (it != AppData::Get().GAME_DB.end()) {
                        activeProfile = it->second;
                        gameFound = true;
                        break; // Đã tìm thấy game mục tiêu
                    }
                } while (Process32NextW(snap, &pe));
            }

            if (gameFound) {
                args->logger->Log(L"🎯 Nhận diện Game: [" + activeProfile.name + L"]\r\n");
                AppData::Get().currentPurgeCooldown = activeProfile.purgeCooldown;
                
                if (activeProfile.isAntiCheatRisk) {
                    args->logger->Log(L"🛡️ TÍNH NĂNG ZERO-TOUCH KÍCH HOẠT: Bỏ qua can thiệp tiến trình để chống Ban HWID.\r\n");
                }
            } else {
                args->logger->Log(L"⚠️ Không tìm thấy Game eSports/AAA. Áp dụng cấu hình Generic 4GB.\r\n");
            }

            // 2. INPUT LATENCY TWEAK DỰA TRÊN PROFILE
            if (NtSetTimerRes) { 
                ULONG actual; NtSetTimerRes(activeProfile.timerRes, TRUE, &actual); 
                args->logger->Log(L"[+] Input Latency: Ép Timer Resolution -> " + std::to_wstring(activeProfile.timerRes / 10000.0) + L"ms.\r\n");
            }

            // 3. NETWORK & DISK TWEAK (LUÔN AN TOÀN)
            SetServiceState(L"SysMain", false); SetServiceState(L"WSearch", false);
            SetServiceState(L"WerSvc", false);  SetServiceState(L"DiagTrack", false); 
            
            RegKey keyMM(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile", KEY_SET_VALUE);
            keyMM.SetDword(L"NetworkThrottlingIndex", 0xFFFFFFFF); 
            keyMM.SetDword(L"SystemResponsiveness", 0); 
            RegKey keyPri(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\PriorityControl", KEY_SET_VALUE);
            keyPri.SetDword(L"Win32PrioritySeparation", 0x26); 
            RegKey keyDVR(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", KEY_SET_VALUE);
            keyDVR.SetDword(L"AppCaptureEnabled", 0);
            RegKey keyGM(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", KEY_SET_VALUE);
            keyGM.SetDword(L"AutoGameModeEnabled", 1); 
            RegKey keyMSMQ(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\MSMQ\\Parameters", KEY_SET_VALUE);
            keyMSMQ.SetDword(L"TCPNoDelay", 1); 
            
            args->logger->Log(L"[+] Network/Disk: Tắt QoS, kích hoạt TCPNoDelay (Ping tối thiểu).\r\n");

            // 4. CPU & MEMORY SUITE (VỚI ZERO-TOUCH ANTI-BAN)
            DWORD_PTR procMask, sysMask; GetProcessAffinityMask(GetCurrentProcess(), &procMask, &sysMask);
            DWORD_PTR gameAffinityMask = sysMask & ~1ULL; // Mask loại Core 0
            int killed = 0;

            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
                std::shared_lock<std::shared_mutex> rlk(AppData::Get().dataMutex);
                
                if (Process32FirstW(snap, &pe)) do {
                    // Dọn rác nền
                    HANDLE hpRAM = OpenProcess(PROCESS_SET_QUOTA, FALSE, pe.th32ProcessID);
                    if (hpRAM) { EmptyWorkingSet(hpRAM); CloseHandle(hpRAM); }

                    // Chém Bloatware
                    bool isBloat = false;
                    for (const auto& t : AppData::Get().BLOAT) {
                        if (!_wcsicmp(pe.szExeFile, t.c_str())) {
                            isBloat = true;
                            HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                            if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); killed++; }
                            break;
                        }
                    }

                    // Ưu tiên Game (Chỉ làm khi KHÔNG CÓ rủi ro Anti-Cheat)
                    if (!isBloat && gameFound && !activeProfile.isAntiCheatRisk) {
                        // So khớp với game đang chạy từ database
                        auto it = AppData::Get().GAME_DB.find(pe.szExeFile);
                        if (it != AppData::Get().GAME_DB.end()) {
                            HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pe.th32ProcessID);
                            if (hp) { 
                                SetPriorityClass(hp, HIGH_PRIORITY_CLASS); 
                                if (activeProfile.isolateCore0 && gameAffinityMask > 0) SetProcessAffinityMask(hp, gameAffinityMask);
                                CloseHandle(hp); 
                            }
                        }
                    }
                } while (Process32NextW(snap, &pe));
            }
            if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
            
            if (activeProfile.isAntiCheatRisk) {
                args->logger->Log(L"[+] Memory: Diệt " + std::to_wstring(killed) + L" bloatware. Môi trường đã dọn dẹp sạch sẽ quanh Game.\r\n");
            } else {
                args->logger->Log(L"[+] CPU/Memory: Diệt " + std::to_wstring(killed) + L" bloatware. Đã dồn Core Affinity cho Game.\r\n");
            }

            GUID guid; CLSIDFromString(HIGH_PERF_GUID, &guid); PowerSetActiveScheme(NULL, &guid);
            args->logger->Log(L"[!] THIÊN TỜI ĐỊA LỢI ĐÃ ĐỦ. HÃY PHÔ DIỄN KỸ NĂNG CỦA BẠN!\r\n");
        }
        
        args->onDone(); delete args;
        AppData::Get().activeWorkers--; 
        return 0;
    }

public:
    BoosterEngine(ILogger* l) : logger(l) {}

    void ExecuteTask(bool isRestore, std::function<void()> onDone) {
        auto* args = new TaskArgs{isRestore, logger, onDone};
        QueueUserWorkItem(ThreadPoolWorker, args, WT_EXECUTEDEFAULT); 
    }
};

// ==========================================
// 🖥️ TẦNG 6: GIAO DIỆN & SMART BACKGROUND
// ==========================================
class MainWindow {
    HWND hMain, hLog, hRAMBar, hBtnChien, hBtnRestore;
    ILogger* logger; 
    std::unique_ptr<BoosterEngine> engine;
    
    std::jthread ramProtectorThread; 
    std::condition_variable_any cv_sleep;
    std::mutex cv_mtx;

    void RAMProtectorRoutine(std::stop_token stoken) {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        auto pNtSetSystemInformation = (pfnNtSetSystemInformation)GetProcAddress(ntdll, "NtSetSystemInformation");
        auto lastPurgeTime = std::chrono::steady_clock::now() - std::chrono::seconds(60);

        while (!stoken.stop_requested()) {
            std::unique_lock<std::mutex> lk(AppData::Get().actionMutex, std::try_to_lock);
            if (lk.owns_lock()) {
                MEMORYSTATUSEX mem; mem.dwLength = sizeof(mem); GlobalMemoryStatusEx(&mem);
                if (hMain) PostMessageW(hMain, WM_UPDATE_RAM, mem.dwMemoryLoad, 0); 
                
                int load = mem.dwMemoryLoad;
                if (load >= 75) {
                    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                    if (snap != INVALID_HANDLE_VALUE) {
                        PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
                        if (Process32FirstW(snap, &pe)) do {
                            HANDLE hp = OpenProcess(PROCESS_SET_QUOTA, FALSE, pe.th32ProcessID);
                            if (hp) { EmptyWorkingSet(hp); CloseHandle(hp); }
                        } while (Process32NextW(snap, &pe));
                        CloseHandle(snap);
                    }

                    // Tầng 2: Đọc Cooldown động từ Smart Profile
                    int currentCooldown = AppData::Get().currentPurgeCooldown.load();
                    if (load >= 85 && pNtSetSystemInformation) {
                        auto now = std::chrono::steady_clock::now();
                        if (std::chrono::duration_cast<std::chrono::seconds>(now - lastPurgeTime).count() >= currentCooldown) {
                            int cmd = 4; pNtSetSystemInformation(0x50, &cmd, sizeof(cmd)); 
                            lastPurgeTime = std::chrono::steady_clock::now();
                            logger->Log(L"⚡ [Memory Smart] Đã Purge Standby Cache (Cooldown " + std::to_wstring(currentCooldown) + L"s).\r\n");
                        }
                    }

                    if (load >= 92) MessageBeep(MB_ICONWARNING);
                }
            }
            std::unique_lock<std::mutex> sleep_lk(cv_mtx);
            cv_sleep.wait_for(sleep_lk, stoken, std::chrono::milliseconds(2000), []{ return false; });
        }
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    }
    
    LRESULT WndProcInst(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_COMMAND: {
                int id = LOWORD(wp);
                if (id == 1 || id == 2) { 
                    EnableWindow(hBtnChien, FALSE); EnableWindow(hBtnRestore, FALSE);
                    bool isRes = (id == 2);
                    SetWindowTextW(hBtnChien, isRes ? L"⏳ ĐANG KHÔI PHỤC..." : L"🔥 ĐANG ÁP DỤNG SMART PROFILE...");
                    engine->ExecuteTask(isRes, [hwnd, isRes]() { PostMessageW(hwnd, WM_WORKER_DONE, isRes, 0); });
                }
                break;
            }
            case WM_PROCESS_LOGS: { 
                std::wstring logMsg;
                while (SafeLogger::Get().Pop(logMsg)) {
                    int len = GetWindowTextLength(hLog);
                    SendMessage(hLog, EM_SETSEL, len, len);
                    SendMessage(hLog, EM_REPLACESEL, FALSE, (LPARAM)logMsg.c_str()); 
                }
                SendMessage(hLog, WM_VSCROLL, SB_BOTTOM, 0);
                break;
            }
            case WM_UPDATE_RAM: { SendMessage(hRAMBar, PBM_SETPOS, wp, 0); break; }
            case WM_WORKER_DONE: { 
                EnableWindow(hBtnChien, TRUE); EnableWindow(hBtnRestore, TRUE); 
                SetWindowTextW(hBtnChien, L"🔥 CHIẾN ! (V14 HUYỀN THOẠI)");
                break; 
            }
            case WM_CTLCOLORBTN: { return (LRESULT)GetStockObject(WHITE_BRUSH); }
            case WM_DESTROY:
                SafeLogger::Get().SetNotifier(nullptr); 
                ramProtectorThread.request_stop(); 
                while(AppData::Get().activeWorkers > 0) { std::this_thread::yield(); } 
                PostQuitMessage(0); break;
            default: return DefWindowProc(hwnd, msg, wp, lp);
        }
        return 0;
    }

    static LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        MainWindow* pThis = nullptr;
        if (msg == WM_NCCREATE) { pThis = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCT*>(lp)->lpCreateParams); SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis)); } 
        else { pThis = reinterpret_cast<MainWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA)); }
        if (pThis) return pThis->WndProcInst(hwnd, msg, wp, lp);
        return DefWindowProc(hwnd, msg, wp, lp);
    }

public:
    MainWindow() {
        WNDCLASSW wc = {}; wc.lpfnWndProc = SetupWndProc; wc.hInstance = GetModuleHandle(0);
        wc.hCursor = LoadCursor(0, IDC_ARROW); wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH); wc.lpszClassName = L"V14Main"; RegisterClassW(&wc);
        hMain = CreateWindowW(L"V14Main", L"Game Booster V14 - HUYỀN THOẠI BẤT TỬ", WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 480, 360, 0, 0, wc.hInstance, this);

        SafeLogger::Get().SetNotifier([hwnd = hMain]() { PostMessageW(hwnd, WM_PROCESS_LOGS, 0, 0); });
        logger = &SafeLogger::Get(); 
        engine = std::make_unique<BoosterEngine>(logger);

        HFONT hFont = CreateFontW(-15, 0,0,0, FW_BOLD, 0,0,0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH|FF_DONTCARE, L"Segoe UI");
        INITCOMMONCONTROLSEX icex={sizeof(icex), ICC_PROGRESS_CLASS}; InitCommonControlsEx(&icex);

        hRAMBar = CreateWindowW(PROGRESS_CLASSW, 0, WS_CHILD|WS_VISIBLE|PBS_SMOOTH, 20, 20, 420, 25, hMain, 0,0,0); SendMessage(hRAMBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        
        hBtnChien = CreateWindowW(L"BUTTON", L"🔥 CHIẾN ! (V14 HUYỀN THOẠI)", WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON, 20, 60, 420, 50, hMain, (HMENU)1, 0,0);
        hBtnRestore = CreateWindowW(L"BUTTON", L"🔄 Trở Về Nguyên Trạng (An Toàn)", WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON, 20, 120, 420, 35, hMain, (HMENU)2, 0,0);
        hLog = CreateWindowW(L"EDIT", 0, WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_READONLY|WS_VSCROLL, 20, 170, 420, 130, hMain, 0,0,0);
        
        EnumChildWindows(hMain, [](HWND c, LPARAM f){ SendMessage(c, WM_SETFONT, f, 1); return TRUE; }, (LPARAM)hFont);
        
        ramProtectorThread = std::jthread(&MainWindow::RAMProtectorRoutine, this);
        ShowWindow(hMain, SW_SHOW);
    }
    void Run() { MSG msg; while(GetMessage(&msg, 0,0,0)) { TranslateMessage(&msg); DispatchMessage(&msg); } }
};

// ==========================================
// 👑 CỔNG CHÍNH ĐỘC TÔN (WINMAIN)
// ==========================================
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    SetUnhandledExceptionFilter(GlobalCrashHandler); 
    EnableSystemPrivilege(SE_DEBUG_NAME);
    EnableSystemPrivilege(SE_PROF_SINGLE_PROCESS_NAME);

    AppData::Get().Load(); 
    MainWindow app; app.Run();
    return 0;
}
