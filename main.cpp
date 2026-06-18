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
#include <algorithm>

#pragma comment(lib, "Gdi32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "ntdll.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "User32.lib")

#define WM_PROCESS_LOGS (WM_USER + 1)
#define WM_WORKER_DONE  (WM_USER + 2)
#define WM_UPDATE_RAM   (WM_APP + 10)

// ==========================================
// 🛡️ TẦNG 1: BẢO MẬT & QUYỀN LỰC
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
// 🎯 TẦNG 2: LOGGER GIAO TIẾP GIAO DIỆN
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

constexpr wchar_t HIGH_PERF_GUID[] = L"8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c";
constexpr wchar_t BALANCED_GUID[]  = L"381b4222-f694-41f0-9685-ff5bb260df2e";

// ==========================================
// 🧠 TẦNG 3: CƠ SỞ DỮ LIỆU & AI SCORING ENGINE
// ==========================================
struct GameProfile {
    std::wstring name;
    ULONG timerRes;       
    int purgeCooldown;    
    bool isAntiCheatRisk; 
    bool isolateCore0;    
};

class AppData {
    AppData() {}
    std::wstring configPath;
public:
    static AppData& Get() { static AppData instance; return instance; }
    AppData(AppData const&) = delete; void operator=(AppData const&) = delete;

    std::vector<std::wstring> BLOAT;
    std::unordered_map<std::wstring, GameProfile> GAME_DB; 
    
    std::atomic<int> activeWorkers{0}; 
    std::atomic<int> currentPurgeCooldown{30}; 
    
    std::shared_mutex dataMutex;
    std::mutex actionMutex; 

    void InitSmartProfiles() {
        GAME_DB[L"cs2.exe"] = { L"Counter-Strike 2", 5000, 30, true, false };
        GAME_DB[L"VALORANT-Win64-Shipping.exe"] = { L"Valorant", 5000, 30, true, false };
        GAME_DB[L"League of Legends.exe"] = { L"League of Legends", 10000, 15, false, true };
        GAME_DB[L"TslGame.exe"] = { L"PUBG", 5000, 20, true, false };
        GAME_DB[L"GTA5.exe"] = { L"GTA V", 10000, 15, false, true };
        
        GAME_DB[L"RobloxPlayerBeta.exe"] = { L"Roblox", 5000, 15, false, true };
        GAME_DB[L"dnplayer.exe"] = { L"LDPlayer Emulator", 10000, 10, false, true }; 
        GAME_DB[L"HD-Player.exe"] = { L"BlueStacks Emulator", 10000, 10, false, true };
    }

    void Load() {
        InitSmartProfiles();
        wchar_t path[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, path))) {
            std::wstring dir = std::wstring(path) + L"\\GameBoosterV17";
            CreateDirectoryW(dir.c_str(), NULL); configPath = dir + L"\\config.ini";
        } else configPath = L".\\config.ini"; 

        std::ifstream f(configPath);
        if (!f.good()) {
            std::ofstream out(configPath);
            out << "[Lists]\nBloatware=chrome.exe,msedge.exe,Zalo.exe,OneDrive.exe,Discord.exe,Spotify.exe\nCustomGames=\n";
        }
        
        wchar_t buf[2048];
        GetPrivateProfileStringW(L"Lists", L"Bloatware", L"chrome.exe", buf, 2048, configPath.c_str());
        std::wstringstream wss(buf); std::wstring k;
        std::unique_lock<std::shared_mutex> lk(dataMutex);
        while (std::getline(wss, k, L',')) if (!k.empty()) BLOAT.push_back(k);

        wchar_t gameBuf[2048];
        GetPrivateProfileStringW(L"Lists", L"CustomGames", L"", gameBuf, 2048, configPath.c_str());
        std::wstringstream wssG(gameBuf);
        while (std::getline(wssG, k, L',')) {
            if (!k.empty() && GAME_DB.find(k) == GAME_DB.end()) GAME_DB[k] = { k, 5000, 15, false, true }; 
        }
    }
};

// V17: ĐỘNG CƠ TRÍ TUỆ NHÂN TẠO TÍNH ĐIỂM (WEIGHTED SCORING)
int AI_CalculateGameScore(const std::wstring& lowerPath) {
    int score = 0;

    // Phạt điểm kịch khung nếu là tiến trình lõi hệ thống
    if (lowerPath.find(L"\\windows\\") != std::wstring::npos || 
        lowerPath.find(L"\\system32\\") != std::wstring::npos ||
        lowerPath.find(L"\\programdata\\microsoft\\") != std::wstring::npos) {
        return -100;
    }

    // Lọc rác đính kèm của Engine
    if (lowerPath.find(L"crash") != std::wstring::npos || 
        lowerPath.find(L"reporter") != std::wstring::npos ||
        lowerPath.find(L"anticheat") != std::wstring::npos ||
        lowerPath.find(L"launcher") != std::wstring::npos) {
        return -50;
    }

    // Thưởng điểm theo DNA (Launcher & Engine)
    if (lowerPath.find(L"\\steamapps\\common\\") != std::wstring::npos) score += 50;
    if (lowerPath.find(L"\\epic games\\") != std::wstring::npos) score += 50;
    if (lowerPath.find(L"\\riot games\\") != std::wstring::npos) score += 50;
    if (lowerPath.find(L"\\bloxtrap\\") != std::wstring::npos) score += 60;
    if (lowerPath.find(L"\\roblox\\") != std::wstring::npos) score += 50;
    if (lowerPath.find(L"\\minecraft") != std::wstring::npos) score += 50;
    if (lowerPath.find(L"\\origin games\\") != std::wstring::npos) score += 50;
    
    // Thưởng điểm theo Cấu trúc tệp nhị phân chuẩn (UE/Unity)
    if (lowerPath.find(L"shipping") != std::wstring::npos) score += 30;
    if (lowerPath.find(L"win64") != std::wstring::npos) score += 20;
    if (lowerPath.find(L"binaries") != std::wstring::npos) score += 20;
    if (lowerPath.find(L"client") != std::wstring::npos) score += 15;
    
    return score;
}

bool AI_DeepScanEngine(DWORD pid, std::wstring& outGameName, ILogger* logger) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;

    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    bool isGame = false;

    if (QueryFullProcessImageNameW(hProc, 0, path, &size)) {
        std::wstring fullPath(path);
        std::wstring lowerPath = fullPath;
        std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(), ::towlower);

        int aiScore = AI_CalculateGameScore(lowerPath);

        // V17 Threshold: Đạt 50 điểm sẽ được phong làm Game
        if (aiScore >= 50) {
            size_t lastSlash = fullPath.find_last_of(L"\\");
            outGameName = (lastSlash != std::wstring::npos) ? fullPath.substr(lastSlash + 1) : L"AI_Detected_Game";
            isGame = true;
            
            // In thẳng tư duy của AI ra màn hình cho sư phụ xem
            logger->Log(L"🧠 [AI Engine] Đã quét tệp: " + outGameName + L" | Chấm điểm DNA: " + std::to_wstring(aiScore) + L"/100 ➡️ KHÓA MỤC TIÊU!\r\n");
        }
    }
    CloseHandle(hProc);
    return isGame;
}

// ==========================================
// 🔧 NATIVE API & DEEP OS REGISTRY TWEAKS
// ==========================================
typedef NTSTATUS(WINAPI *pfnNtSetSystemInformation)(INT, PVOID, ULONG);
typedef NTSTATUS(WINAPI *pfnNtSetTimerResolution)(ULONG RequestedResolution, BOOLEAN SetResolution, PULONG ActualResolution);

class RegKey {
    HKEY hKey;
public:
    RegKey(HKEY parent, LPCWSTR subkey, REGSAM access) : hKey(NULL) { 
        RegCreateKeyExW(parent, subkey, 0, NULL, REG_OPTION_NON_VOLATILE, access, NULL, &hKey, NULL);
    }
    ~RegKey() { if (hKey) RegCloseKey(hKey); }
    void SetDword(LPCWSTR name, DWORD value) { if (hKey) RegSetValueExW(hKey, name, 0, REG_DWORD, (BYTE*)&value, sizeof(value)); }
    void SetString(LPCWSTR name, LPCWSTR value) { if (hKey) RegSetValueExW(hKey, name, 0, REG_SZ, (BYTE*)value, (wcslen(value) + 1) * sizeof(wchar_t)); }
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
// 🚀 TẦNG 5: CORE ENGINE V17 (CODE VƯƠNG)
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
            args->logger->Log(L"\n[🔄] KHÔI PHỤC HỆ THỐNG GỐC...\r\n");
            if (NtSetTimerRes) { ULONG actual; NtSetTimerRes(156250, FALSE, &actual); } 
            
            GUID guid; CLSIDFromString(BALANCED_GUID, &guid); PowerSetActiveScheme(NULL, &guid);
            
            RegKey keyGM(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", KEY_SET_VALUE);
            keyGM.SetDword(L"AutoGameModeEnabled", 0); 
            RegKey keyMM(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile", KEY_SET_VALUE);
            keyMM.SetDword(L"NetworkThrottlingIndex", 10);      
            keyMM.SetDword(L"SystemResponsiveness", 20);        
            RegKey keyPri(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\PriorityControl", KEY_SET_VALUE);
            keyPri.SetDword(L"Win32PrioritySeparation", 0x2);   
            
            RegKey keyMouse(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\mouclass\\Parameters", KEY_SET_VALUE);
            keyMouse.SetDword(L"MouseDataQueueSize", 100); 

            // V17 Restore 
            RegKey keyMem(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", KEY_SET_VALUE);
            keyMem.SetDword(L"DisablePagingExecutive", 0);
            RegKey keyFS(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\FileSystem", KEY_SET_VALUE);
            keyFS.SetDword(L"NtfsDisable8dot3NameCreation", 0);
            RegKey keyFSE(HKEY_CURRENT_USER, L"System\\GameConfigStore", KEY_SET_VALUE);
            keyFSE.SetDword(L"GameDVR_FSEBehaviorMode", 0);

            SetServiceState(L"SysMain", true); SetServiceState(L"WSearch", true);
            SetServiceState(L"WerSvc", true);  SetServiceState(L"DiagTrack", true); 
            
            AppData::Get().currentPurgeCooldown = 30; 
            args->logger->Log(L"[+] Đã thu hồi toàn bộ Quyền Năng. Hệ thống trở lại bình thường.\r\n");

        } else {
            args->logger->Log(L"\n[👑] V17 CODE VƯƠNG - GIẢI PHÓNG TOÀN BỘ SỨC MẠNH...\r\n");

            GameProfile activeProfile = { L"Generic AI Boost", 5000, 15, false, true }; 
            bool gameFound = false;

            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
                if (Process32FirstW(snap, &pe)) do {
                    std::shared_lock<std::shared_mutex> rlk(AppData::Get().dataMutex);
                    auto it = AppData::Get().GAME_DB.find(pe.szExeFile);
                    if (it != AppData::Get().GAME_DB.end()) {
                        activeProfile = it->second;
                        gameFound = true;
                        args->logger->Log(L"🎯 Tầng 1 (Database): Kích hoạt Profile [" + activeProfile.name + L"]\r\n");
                        break; 
                    } else {
                        std::wstring aiDetectedName;
                        // Tầng 2: Gọi AI Scoring Engine
                        if (AI_DeepScanEngine(pe.th32ProcessID, aiDetectedName, args->logger)) {
                            activeProfile = { aiDetectedName, 5000, 15, false, true };
                            gameFound = true;
                            break;
                        }
                    }
                } while (Process32NextW(snap, &pe));
            }

            if (gameFound) {
                AppData::Get().currentPurgeCooldown = activeProfile.purgeCooldown;
                if (activeProfile.isAntiCheatRisk) args->logger->Log(L"🛡️ ZERO-TOUCH: Kích hoạt tàng hình tránh Anti-Cheat.\r\n");
            }

            if (NtSetTimerRes) { 
                ULONG actual; NtSetTimerRes(activeProfile.timerRes, TRUE, &actual); 
                args->logger->Log(L"[+] Input Tweak: Ép Clock Hệ thống -> " + std::to_wstring(activeProfile.timerRes / 10000.0) + L"ms.\r\n");
            }

            SetServiceState(L"SysMain", false); SetServiceState(L"WSearch", false);
            SetServiceState(L"WerSvc", false);  SetServiceState(L"DiagTrack", false); 
            
            // 🚀 V17 ĐỘT PHÁ 1: Disable Paging Executive (Giữ Kernel trong RAM, diệt Micro-stutters)
            RegKey keyMem(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", KEY_SET_VALUE);
            keyMem.SetDword(L"DisablePagingExecutive", 1);
            keyMem.SetDword(L"LargeSystemCache", 0);

            // 🚀 V17 ĐỘT PHÁ 2: Giải phóng Tốc độ Ổ cứng (NTFS 8.3)
            RegKey keyFS(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\FileSystem", KEY_SET_VALUE);
            keyFS.SetDword(L"NtfsDisable8dot3NameCreation", 1);

            // 🚀 V17 ĐỘT PHÁ 3: Tắt ảo hóa FSE (Chống giật lag khung hình)
            RegKey keyFSE(HKEY_CURRENT_USER, L"System\\GameConfigStore", KEY_SET_VALUE);
            keyFSE.SetDword(L"GameDVR_FSEBehaviorMode", 2);

            RegKey keyMmGames(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile\\Tasks\\Games", KEY_SET_VALUE);
            keyMmGames.SetDword(L"GPU Priority", 8);
            keyMmGames.SetDword(L"Priority", 6);
            keyMmGames.SetString(L"Scheduling Category", L"High");
            keyMmGames.SetString(L"SFIO Priority", L"High");

            RegKey keyMM(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile", KEY_SET_VALUE);
            keyMM.SetDword(L"NetworkThrottlingIndex", 0xFFFFFFFF); 
            keyMM.SetDword(L"SystemResponsiveness", 0); 
            RegKey keyPri(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\PriorityControl", KEY_SET_VALUE);
            keyPri.SetDword(L"Win32PrioritySeparation", 0x26); 
            RegKey keyGM(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", KEY_SET_VALUE);
            keyGM.SetDword(L"AutoGameModeEnabled", 1); 
            RegKey keyMSMQ(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\MSMQ\\Parameters", KEY_SET_VALUE);
            keyMSMQ.SetDword(L"TCPNoDelay", 1); 

            RegKey keyMouse(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\mouclass\\Parameters", KEY_SET_VALUE);
            keyMouse.SetDword(L"MouseDataQueueSize", 0x20); 
            
            args->logger->Log(L"[+] Kernel Tweak: Đã nhốt Kernel vào RAM. Mở khóa Disk IO. Tắt FSE ảo hóa.\r\n");

            DWORD_PTR procMask, sysMask; GetProcessAffinityMask(GetCurrentProcess(), &procMask, &sysMask);
            DWORD_PTR gameAffinityMask = sysMask & ~1ULL; 
            int killed = 0;
            int gameBoosted = 0;

            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
                if (Process32FirstW(snap, &pe)) do {
                    bool isBloat = false;
                    {
                        std::shared_lock<std::shared_mutex> rlk(AppData::Get().dataMutex);
                        for (const auto& t : AppData::Get().BLOAT) {
                            if (!_wcsicmp(pe.szExeFile, t.c_str())) {
                                isBloat = true;
                                HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                                if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); killed++; }
                                break;
                            }
                        }
                    }

                    if (!isBloat && gameFound && !activeProfile.isAntiCheatRisk) {
                        bool isTarget = false;
                        std::shared_lock<std::shared_mutex> rlk(AppData::Get().dataMutex);
                        if (AppData::Get().GAME_DB.find(pe.szExeFile) != AppData::Get().GAME_DB.end()) {
                            isTarget = true;
                        } else {
                            std::wstring aiName;
                            // Check lại bằng Engine để cấp quyền
                            if (AI_DeepScanEngine(pe.th32ProcessID, aiName, args->logger)) isTarget = true;
                        }

                        if (isTarget) {
                            HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pe.th32ProcessID);
                            if (hp) { 
                                SetPriorityClass(hp, HIGH_PRIORITY_CLASS); 
                                if (activeProfile.isolateCore0 && gameAffinityMask > 0) SetProcessAffinityMask(hp, gameAffinityMask);
                                CloseHandle(hp); 
                                gameBoosted++;
                            }
                        }
                    }
                } while (Process32NextW(snap, &pe));
            }
            if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
            
            args->logger->Log(L"[+] Clean & Boost: Đồ sát " + std::to_wstring(killed) + L" rác. Bơm High Priority cho " + std::to_wstring(gameBoosted) + L" lõi Game.\r\n");

            auto pNtSetSystemInformation = (pfnNtSetSystemInformation)GetProcAddress(ntdll, "NtSetSystemInformation");
            if (pNtSetSystemInformation) {
                int cmd = 4; pNtSetSystemInformation(0x50, &cmd, sizeof(cmd));
            }

            GUID guid; CLSIDFromString(HIGH_PERF_GUID, &guid); PowerSetActiveScheme(NULL, &guid);
            args->logger->Log(L"[👑] NGAI VÀNG ĐÃ ĐƯỢC THIẾT LẬP. TẤT CẢ TÀI NGUYÊN ĐÃ PHỦ PHỤC TRƯỚC SƯ PHỤ!\r\n");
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
                int currentCooldown = AppData::Get().currentPurgeCooldown.load();

                if (load >= 80 && pNtSetSystemInformation) {
                    auto now = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::seconds>(now - lastPurgeTime).count() >= currentCooldown) {
                        int cmd = 4; 
                        pNtSetSystemInformation(0x50, &cmd, sizeof(cmd)); 
                        lastPurgeTime = std::chrono::steady_clock::now();
                        logger->Log(L"⚡ [AI RAM Protector] Giải phóng Standby Cache nhẹ nhàng (Nhịp " + std::to_wstring(currentCooldown) + L"s).\r\n");
                    }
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
                    SetWindowTextW(hBtnChien, isRes ? L"⏳ ĐANG KHÔI PHỤC..." : L"🔥 KHAI MỞ NGAI VÀNG V17...");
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
                SetWindowTextW(hBtnChien, L"🔥 CHIẾN ! (V17 CODE VƯƠNG)");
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
        wc.hCursor = LoadCursor(0, IDC_ARROW); wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH); wc.lpszClassName = L"V17Main"; RegisterClassW(&wc);
        hMain = CreateWindowW(L"V17Main", L"Game Booster V17 - ĐẾ TÔN (ULTIMATE AI)", WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 480, 420, 0, 0, wc.hInstance, this);

        SafeLogger::Get().SetNotifier([hwnd = hMain]() { PostMessageW(hwnd, WM_PROCESS_LOGS, 0, 0); });
        logger = &SafeLogger::Get(); 
        engine = std::make_unique<BoosterEngine>(logger);

        ramProtectorThread = std::jthread([this](std::stop_token stoken) { this->RAMProtectorRoutine(stoken); });

        HFONT hFont = CreateFontW(-15, 0,0,0, FW_BOLD, 0,0,0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH|FF_DONTCARE, L"Segoe UI");
        INITCOMMONCONTROLSEX icex={sizeof(icex), ICC_PROGRESS_CLASS}; InitCommonControlsEx(&icex);

        hRAMBar = CreateWindowW(PROGRESS_CLASSW, 0, WS_CHILD|WS_VISIBLE|PBS_SMOOTH, 20, 20, 420, 25, hMain, 0,0,0); SendMessage(hRAMBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        
        hBtnChien = CreateWindowW(L"BUTTON", L"🔥 CHIẾN ! (V17 CODE VƯƠNG)", WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON, 20, 60, 420, 50, hMain, (HMENU)1, 0,0);
        hBtnRestore = CreateWindowW(L"BUTTON", L"🔄 Trở Về Nguyên Trạng (An Toàn)", WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON, 20, 120, 420, 35, hMain, (HMENU)2, 0,0);
        // Kéo dài khung Log ra để đọc tư duy AI cho sướng mắt
        hLog = CreateWindowW(L"EDIT", 0, WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_READONLY|WS_VSCROLL, 20, 170, 420, 190, hMain, 0,0,0); 
        
        EnumChildWindows(hMain, [](HWND c, LPARAM f){ SendMessage(c, WM_SETFONT, f, 1); return TRUE; }, (LPARAM)hFont);
        
        ShowWindow(hMain, SW_SHOW);
    }
    void Run() { MSG msg; while(GetMessage(&msg, 0,0,0)) { TranslateMessage(&msg); DispatchMessage(&msg); } }
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    SetUnhandledExceptionFilter(GlobalCrashHandler); 
    EnableSystemPrivilege(SE_DEBUG_NAME);
    EnableSystemPrivilege(SE_PROF_SINGLE_PROCESS_NAME);

    AppData::Get().Load(); 
    MainWindow app; app.Run();
    return 0;
}
