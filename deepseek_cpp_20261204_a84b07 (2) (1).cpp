// FFExternal.cpp - painel external completo com key GUIZINV1
// Compilar com CMake (recomendado) ou:
// cl /std:c++17 /EHsc /O2 /MT /I imgui /I imgui\backends FFExternal.cpp imgui\imgui.cpp imgui\imgui_draw.cpp imgui\imgui_tables.cpp imgui\imgui_widgets.cpp imgui\backends\imgui_impl_win32.cpp imgui\backends\imgui_impl_dx11.cpp /link d3d11.lib dxgi.lib dwmapi.lib user32.lib gdi32.lib /SUBSYSTEM:WINDOWS

#include <windows.h>
#include <d3d11.h>
#include <tlhelp32.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <fstream>
#include <cwctype>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

// ============================ KEY ============================
static const wchar_t* VALID_KEYS[] = { L"GUIZINV1" };
static const int VALID_KEYS_COUNT = 1;

static bool CheckKey(const std::wstring& in) {
    for (int i = 0; i < VALID_KEYS_COUNT; ++i)
        if (_wcsicmp(in.c_str(), VALID_KEYS[i]) == 0) return true;
    return false;
}

// ============================ MEMÓRIA ============================
class Mem {
public:
    HANDLE handle = nullptr;
    uint32_t pid = 0;

    bool Attach(const std::wstring& proc) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe{ sizeof(pe) };
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            if (_wcsicmp(pe.szExeFile, proc.c_str()) == 0) {
                pid = pe.th32ProcessID;
                handle = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE |
                                     PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
                                     FALSE, pid);
                break;
            }
        }
        CloseHandle(snap);
        return handle != nullptr;
    }
    void Detach() { if (handle) { CloseHandle(handle); handle = nullptr; } }

    uintptr_t ModuleBase(const std::wstring& mod) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32W me{ sizeof(me) };
        uintptr_t base = 0;
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
            if (_wcsicmp(me.szModule, mod.c_str()) == 0) { base = (uintptr_t)me.modBaseAddr; break; }
        }
        CloseHandle(snap);
        return base;
    }
    template<typename T> T Read(uintptr_t a) {
        T o{}; if (!handle) return o;
        ReadProcessMemory(handle, (LPCVOID)a, &o, sizeof(T), nullptr); return o;
    }
    template<typename T> bool Write(uintptr_t a, const T& v) {
        if (!handle) return false;
        SIZE_T w = 0;
        return WriteProcessMemory(handle, (LPVOID)a, &v, sizeof(T), &w) && w == sizeof(T);
    }
    bool ReadBuf(uintptr_t a, void* b, size_t s) {
        return handle && ReadProcessMemory(handle, (LPCVOID)a, b, s, nullptr);
    }
};

// ============================ ESTRUTURAS ============================
struct Vec3 { float x, y, z; };
struct ViewMatrix { float m[16]; };
struct Player {
    uintptr_t addr = 0;
    Vec3 origin{}, head{};
    int health = 0, team = 0;
    bool valid = false;
    wchar_t name[32] = L"Player";
};

namespace Off {
    constexpr uintptr_t GameMatch=0x90, MatchEntities=0x128, MatchLocalPlayer=0xD8;
    constexpr uintptr_t ListItemsArray=0x10, ListItemsCount=0x18, ListArrayData=0x20;
    constexpr uintptr_t PlayerTeam=0x430, PlayerNickname=0x490;
    constexpr uintptr_t PlayerCachedTrans=0x58, PlayerDataPool=0x70;
    constexpr uintptr_t PlayerFollowCamera=0x690, CameraMainTrans=0x3E8;
    constexpr uintptr_t BoneHead=0x6A0, BoneHip=0x6A8, BoneNeck=0x6B0, BoneRoot=0x6C8;
    constexpr uintptr_t BoneLeftAnkle=0x6D8, BoneRightAnkle=0x6E0;
    constexpr uintptr_t BoneLeftFoot=0x6E8, BoneRightFoot=0x6F0;
    constexpr uintptr_t BoneLeftHand=0x6F8, BoneRightHand=0x698;
    constexpr uintptr_t BoneLeftShoulder=0x708, BoneRightShoulder=0x710;
    constexpr uintptr_t BoneLeftWrist=0x720, BoneRightWrist=0x718;
    constexpr uintptr_t BoneLeftElbow=0x730, BoneRightElbow=0x728;
    constexpr uintptr_t TransformMatrix=0x10, StrLength=0x10, StrData=0x14;
}

// ============================ GLOBAIS ============================
static Mem g_mem;
static std::atomic<bool> g_running{true}, g_ready{false};
static std::vector<Player> g_players;
static ViewMatrix g_view{};
static Vec3 g_localOrigin{}, g_localAng{};
static int g_myTeam = -1;
static uintptr_t g_localPlayer=0, g_moduleBase=0, g_gameInst=0, g_healthOff=0, g_viewOff=0;
static std::string g_status = "iniciando...";

struct Config {
    bool espMaster=true, espBox=true, espSkel=true, espHealth=true;
    bool espName=true, espDist=true, espLine=false, espHeadDot=true;
    bool aimEnabled=true, aimTeamCheck=true, burstMode=false;
    float fov=15.f, smooth=8.f, maxDist=400.f, sens=1.f, triggerAngle=2.f;
    int keyIdx=0, burstCount=3, cooldownMs=200, shotIntervalMs=60;
    bool streamProof=true;
};
static Config cfg;

// ============================ UTIL ============================
static Vec3 GetBonePos(uintptr_t player, uintptr_t off) {
    uintptr_t bt = g_mem.Read<uintptr_t>(player + off);
    if (!bt || bt < 0x10000) return {};
    uintptr_t pd = g_mem.Read<uintptr_t>(bt + Off::TransformMatrix);
    if (!pd || pd < 0x10000) return {};
    Vec3 p = g_mem.Read<Vec3>(pd);
    if (!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)) return {};
    return p;
}
static void ReadName(uintptr_t player, Player& out) {
    uintptr_t str = g_mem.Read<uintptr_t>(player + Off::PlayerNickname);
    if (!str || str < 0x10000) return;
    int len = g_mem.Read<int>(str + Off::StrLength);
    if (len <= 0 || len > 31) return;
    uintptr_t data = g_mem.Read<uintptr_t>(str + Off::StrData);
    if (!data || data < 0x10000) return;
    wchar_t buf[32]{}; 
    if (!g_mem.ReadBuf(data, buf, len*sizeof(wchar_t))) return;
    buf[len]=0; wmemcpy(out.name, buf, len+1);
}
static bool ReadPlayer(uintptr_t p, int myTeam, Player& out) {
    if (!p || p < 0x10000) return false;
    out.addr = p;
    out.team = g_mem.Read<int>(p + Off::PlayerTeam);
    out.head = GetBonePos(p, Off::BoneHead);
    out.origin = GetBonePos(p, Off::BoneRoot);
    if (out.origin.x==0 && out.origin.z==0) out.origin = out.head;
    if (out.head.x==0 && out.head.z==0) return false;
    if (out.team == myTeam) return false;
    ReadName(p, out); out.valid = true; return true;
}

// ============================ AUTO-DESCOBERTA ============================
static std::wstring FindGameProcess() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return L"";
    PROCESSENTRY32W pe{ sizeof(pe) };
    std::wstring found;
    for (BOOL ok = Process32FirstW(snap,&pe); ok; ok = Process32NextW(snap,&pe)) {
        std::wstring n = pe.szExeFile;
        for (auto& c : n) c = towlower(c);
        if (n.find(L"free")!=std::wstring::npos || n.find(L"fire")!=std::wstring::npos ||
            n.find(L"garena")!=std::wstring::npos) { found = pe.szExeFile; break; }
    }
    CloseHandle(snap); return found;
}
static bool ValidateGameInst(uintptr_t sa) {
    uintptr_t game = g_mem.Read<uintptr_t>(sa);
    if (!game || game < 0x10000 || (game&0x7)!=0) return false;
    uintptr_t match = g_mem.Read<uintptr_t>(game + Off::GameMatch);
    if (!match || match < 0x10000) return false;
    uintptr_t list = g_mem.Read<uintptr_t>(match + Off::MatchEntities);
    if (!list || list < 0x10000) return false;
    uintptr_t arr = g_mem.Read<uintptr_t>(list + Off::ListItemsArray);
    int count = g_mem.Read<int>(list + Off::ListItemsCount);
    if (!arr || count<=0 || count>200) return false;
    uintptr_t first = g_mem.Read<uintptr_t>(arr + Off::ListArrayData);
    if (!first || first < 0x10000) return false;
    int team = g_mem.Read<int>(first + Off::PlayerTeam);
    return team>=0 && team<=10;
}
static uintptr_t FindGameInst(uintptr_t mb) {
    IMAGE_DOS_HEADER dos{};
    if (!g_mem.ReadBuf(mb, &dos, sizeof(dos)) || dos.e_magic!=IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS64 nt{};
    if (!g_mem.ReadBuf(mb+dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature!=IMAGE_NT_SIGNATURE) return 0;
    for (int i=0; i<nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER sec{};
        uintptr_t sa = mb+dos.e_lfanew+sizeof(IMAGE_NT_HEADERS64)+i*sizeof(sec);
        if (!g_mem.ReadBuf(sa, &sec, sizeof(sec))) continue;
        if (!(sec.Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        uintptr_t ss = mb + sec.VirtualAddress;
        size_t sz = sec.Misc.VirtualSize;
        if (sz==0 || sz>0x10000000) continue;
        std::vector<uint8_t> buf(sz);
        if (!g_mem.ReadBuf(ss, buf.data(), sz)) continue;
        for (size_t o=0; o+8<=sz; o+=8) {
            uintptr_t c = *reinterpret_cast<uintptr_t*>(&buf[o]);
            if (c<0x10000) continue;
            if (ValidateGameInst(ss+o)) return ss+o;
        }
    }
    return 0;
}
static uintptr_t FindHealthOff(uintptr_t p) {
    uintptr_t pool = g_mem.Read<uintptr_t>(p + Off::PlayerDataPool);
    if (!pool || pool<0x10000) return 0;
    std::vector<uint8_t> buf(0x200);
    if (!g_mem.ReadBuf(pool, buf.data(), buf.size())) return 0;
    for (size_t o=0; o+4<=buf.size(); o+=4)
        if (*reinterpret_cast<int*>(&buf[o])==100) return o;
    for (size_t o=0; o+4<=buf.size(); o+=4) {
        int v = *reinterpret_cast<int*>(&buf[o]);
        if (v>0 && v<=100) return o;
    }
    return 0;
}
static uintptr_t FindViewOff(uintptr_t local) {
    uintptr_t cam = g_mem.Read<uintptr_t>(local + Off::PlayerFollowCamera);
    if (!cam || cam<0x10000) return 0;
    uintptr_t tr = g_mem.Read<uintptr_t>(cam + Off::CameraMainTrans);
    if (!tr || tr<0x10000) return 0;
    std::vector<uint8_t> buf(0x100);
    if (!g_mem.ReadBuf(tr, buf.data(), buf.size())) return 0;
    for (size_t o=0; o+12<=buf.size(); o+=4) {
        float a = *reinterpret_cast<float*>(&buf[o]);
        float b = *reinterpret_cast<float*>(&buf[o+4]);
        float c = *reinterpret_cast<float*>(&buf[o+8]);
        if (a>=-89&&a<=89&&b>=-180&&b<=180&&std::isfinite(a)&&std::isfinite(b)&&std::isfinite(c))
            return o;
    }
    return 0;
}
static uintptr_t LoadCache(uintptr_t mb) {
    std::ifstream f("cache.bin", std::ios::binary); if (!f) return 0;
    uintptr_t sm=0, si=0; f.read((char*)&sm,8); f.read((char*)&si,8);
    return (sm==mb) ? si : 0;
}
static void SaveCache(uintptr_t mb, uintptr_t inst) {
    std::ofstream f("cache.bin", std::ios::binary);
    f.write((char*)&mb,8); f.write((char*)&inst,8);
}

// ============================ AIMBOT ============================
constexpr float PI_F = 3.14159265358979323846f;
static Vec3 CalcAngle(const Vec3& from, const Vec3& to) {
    Vec3 d{ to.x-from.x, to.y-from.y, to.z-from.z };
    float hyp = std::sqrt(d.x*d.x + d.y*d.y);
    return { -std::atan2(d.z,hyp)*(180.f/PI_F), std::atan2(d.y,d.x)*(180.f/PI_F), 0.f };
}
static Vec3 SmoothAng(const Vec3& from, const Vec3& to, float k) {
    return { from.x + std::remainder(to.x-from.x,360.f)/k,
             from.y + std::remainder(to.y-from.y,360.f)/k, 0.f };
}
static Player* FindTarget(std::vector<Player>& ps, const Vec3& local, const Vec3& view,
                          float fovDeg, float maxDist, bool teamCheck, int myTeam) {
    Player* best = nullptr; float bestFov = fovDeg;
    for (auto& p : ps) {
        if (!p.valid) continue;
        if (teamCheck && p.team == myTeam) continue;
        float dx=p.head.x-local.x, dy=p.head.y-local.y, dz=p.head.z-local.z;
        if (std::sqrt(dx*dx+dy*dy+dz*dz) > maxDist) continue;
        Vec3 w = CalcAngle(local, p.head);
        float dy2 = std::remainder(w.y-view.y,360.f);
        float dp2 = w.x - view.x;
        float fov = std::sqrt(dy2*dy2 + dp2*dp2);
        if (fov < bestFov) { bestFov = fov; best = &p; }
    }
    return best;
}
static bool WriteViewAngles(uintptr_t local, uintptr_t viewOff, const Vec3& ang) {
    if (!viewOff) return false;
    uintptr_t cam = g_mem.Read<uintptr_t>(local + Off::PlayerFollowCamera);
    if (!cam || cam<0x10000) return false;
    uintptr_t tr = g_mem.Read<uintptr_t>(cam + Off::CameraMainTrans);
    if (!tr || tr<0x10000) return false;
    return g_mem.Write<Vec3>(tr + viewOff, ang);
}
static void MoveMouse(float dPitch, float dYaw, float sens) {
    float px = 10.f / sens;
    INPUT in{}; in.type=INPUT_MOUSE;
    in.mi.dx=(LONG)(dYaw*px); in.mi.dy=(LONG)(-dPitch*px);
    in.mi.dwFlags=MOUSEEVENTF_MOVE;
    SendInput(1,&in,sizeof(in));
}
static void Click() {
    INPUT d{}; d.type=INPUT_MOUSE; d.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
    SendInput(1,&d,sizeof(d)); Sleep(12);
    INPUT u{}; u.type=INPUT_MOUSE; u.mi.dwFlags=MOUSEEVENTF_LEFTUP;
    SendInput(1,&u,sizeof(u));
}
struct BurstState { uintptr_t target=0; int fired=0; DWORD lastShot=0; };
static BurstState g_burst;
static bool HandleBurst(uintptr_t tgt, int count, int cd, int interval) {
    if (count<=0) return false;
    DWORD now = GetTickCount();
    if (tgt != g_burst.target) { g_burst.target=tgt; g_burst.fired=0; }
    if (g_burst.fired >= count) {
        if (now - g_burst.lastShot > (DWORD)cd) g_burst.fired=0;
        return false;
    }
    if (g_burst.fired>0 && now-g_burst.lastShot < (DWORD)interval) return true;
    Click(); g_burst.fired++; g_burst.lastShot = now; return true;
}
static bool RunAimbot(const Vec3& local, const Vec3& cur) {
    if (!cfg.aimEnabled || !g_localPlayer) return false;
    bool pressed = false;
    switch (cfg.keyIdx) {
        case 0: pressed = (GetAsyncKeyState(VK_RBUTTON)&0x8000)!=0; break;
        case 1: pressed = (GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0; break;
        case 2: pressed = (GetAsyncKeyState(VK_LSHIFT)&0x8000)!=0; break;
        case 3: pressed = (GetAsyncKeyState(VK_LMENU)&0x8000)!=0; break;
    }
    if (!pressed) { g_burst.target=0; g_burst.fired=0; return false; }
    Player* t = FindTarget(g_players, local, cur, cfg.fov, cfg.maxDist, cfg.aimTeamCheck, g_myTeam);
    if (!t) { g_burst.target=0; return false; }
    Vec3 want = CalcAngle(local, t->head);
    Vec3 next = SmoothAng(cur, want, cfg.smooth);
    bool ok = WriteViewAngles(g_localPlayer, g_viewOff, next);
    if (!ok) {
        float dp = next.x - cur.x;
        float dy = std::remainder(next.y - cur.y, 360.f);
        if (std::fabs(dp)>0.01f || std::fabs(dy)>0.01f) { MoveMouse(dp, dy, cfg.sens); ok=true; }
    }
    if (ok && cfg.burstMode) {
        float dy = std::remainder(want.y-cur.y,360.f);
        float dp = want.x-cur.x;
        if (std::sqrt(dy*dy+dp*dp) <= cfg.triggerAngle)
            HandleBurst(t->addr, cfg.burstCount, cfg.cooldownMs, cfg.shotIntervalMs);
    }
    return ok;
}

// ============================ ESP ============================
static bool W2S(const Vec3& p, const ViewMatrix& vm, int w, int h, Vec3& out) {
    float cx = p.x*vm.m[0]+p.y*vm.m[4]+p.z*vm.m[8]+vm.m[12];
    float cy = p.x*vm.m[1]+p.y*vm.m[5]+p.z*vm.m[9]+vm.m[13];
    float cw = p.x*vm.m[3]+p.y*vm.m[7]+p.z*vm.m[11]+vm.m[15];
    if (cw < 0.01f) return false;
    out.x = (w*0.5f)*((cx/cw)+1.f);
    out.y = (h*0.5f)*(1.f-(cy/cw));
    out.z = cw; return true;
}
static void DrawESP(ImDrawList* dl, const ViewMatrix& vm, int w, int h) {
    for (const auto& pl : g_players) {
        if (!pl.valid) continue;
        Vec3 sh{}, sf{};
        if (!W2S(pl.head,vm,w,h,sh) || !W2S(pl.origin,vm,w,h,sf)) continue;
        float bh = sf.y - sh.y;
        if (bh<4 || bh>h) continue;
        float bw = bh*0.45f;
        ImVec2 tl(sh.x-bw*0.5f, sh.y), br(sh.x+bw*0.5f, sf.y);
        if (cfg.espBox) dl->AddRect(tl,br,IM_COL32(0,255,80,220),0.f,0,1.5f);
        if (cfg.espHealth && pl.health>0) {
            float hp = pl.health/100.f; if (hp>1.f) hp=1.f;
            dl->AddRectFilled(ImVec2(tl.x-5,br.y-bh*hp),ImVec2(tl.x-2,br.y),
                IM_COL32((int)(255*(1-hp)),(int)(255*hp),0,230));
        }
        if (cfg.espSkel) {
            auto ln = [&](uintptr_t a, uintptr_t b) {
                Vec3 pa = GetBonePos(pl.addr,a), pb = GetBonePos(pl.addr,b);
                if ((pa.x==0&&pa.z==0)||(pb.x==0&&pb.z==0)) return;
                Vec3 sa{}, sb{};
                if (W2S(pa,vm,w,h,sa)&&W2S(pb,vm,w,h,sb))
                    dl->AddLine(ImVec2(sa.x,sa.y),ImVec2(sb.x,sb.y),IM_COL32(0,255,255,210),1.5f);
            };
            ln(Off::BoneNeck,Off::BoneHip);
            ln(Off::BoneNeck,Off::BoneLeftShoulder);
            ln(Off::BoneNeck,Off::BoneRightShoulder);
            ln(Off::BoneHip,Off::BoneLeftAnkle);
            ln(Off::BoneHip,Off::BoneRightAnkle);
            ln(Off::BoneLeftShoulder,Off::BoneLeftElbow);
            ln(Off::BoneLeftElbow,Off::BoneLeftWrist);
            ln(Off::BoneLeftWrist,Off::BoneLeftHand);
            ln(Off::BoneRightShoulder,Off::BoneRightElbow);
            ln(Off::BoneRightElbow,Off::BoneRightWrist);
            ln(Off::BoneRightWrist,Off::BoneRightHand);
            ln(Off::BoneLeftAnkle,Off::BoneLeftFoot);
            ln(Off::BoneRightAnkle,Off::BoneRightFoot);
        }
        if (cfg.espHeadDot) dl->AddCircleFilled(ImVec2(sh.x,sh.y),3.f,IM_COL32(255,255,255,240));
        if (cfg.espName) {
            char nm[64]; WideCharToMultiByte(CP_UTF8,0,pl.name,-1,nm,64,nullptr,nullptr);
            ImVec2 ts = ImGui::CalcTextSize(nm);
            dl->AddText(ImVec2(sh.x-ts.x*0.5f,sh.y-ts.y-6),IM_COL32(255,255,255,230),nm);
        }
        if (cfg.espDist) {
            float d = std::sqrt((pl.head.x-g_localOrigin.x)*(pl.head.x-g_localOrigin.x)+
                                (pl.head.y-g_localOrigin.y)*(pl.head.y-g_localOrigin.y)+
                                (pl.head.z-g_localOrigin.z)*(pl.head.z-g_localOrigin.z));
            char b[32]; snprintf(b,sizeof(b),"[%.0fm]",d);
            ImVec2 ts = ImGui::CalcTextSize(b);
            dl->AddText(ImVec2(sh.x-ts.x*0.5f,br.y+2),IM_COL32(200,200,255,230),b);
        }
        if (cfg.espLine)
            dl->AddLine(ImVec2((float)w*0.5f,(float)h),ImVec2(sf.x,sf.y),IM_COL32(0,255,80,180),1.f);
    }
}

// ============================ OVERLAY ============================
static HWND g_hwnd;
static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static IDXGISwapChain* g_swap;
static ID3D11RenderTargetView* g_rtv;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
static LRESULT CALLBACK WndProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if (ImGui_ImplWin32_WndProcHandler(h,m,w,l)) return true;
    if (m==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(h,m,w,l);
}
static bool InitOverlay() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc=WndProc; wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"FFOverlay"; wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    RegisterClassExW(&wc);
    int sw=GetSystemMetrics(SM_CXSCREEN), sh=GetSystemMetrics(SM_CYSCREEN);
    g_hwnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TRANSPARENT|WS_EX_LAYERED|WS_EX_TOOLWINDOW,
        L"FFOverlay",L"FF External",WS_POPUP,0,0,sw,sh,nullptr,nullptr,wc.hInstance,nullptr);
    if (!g_hwnd) return false;
    SetLayeredWindowAttributes(g_hwnd,RGB(0,0,0),0,LWA_COLORKEY);
    if (cfg.streamProof) SetWindowDisplayAffinity(g_hwnd,WDA_EXCLUDEFROMCAPTURE);
    ShowWindow(g_hwnd,SW_SHOW);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount=2; sd.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.Width=sw; sd.BufferDesc.Height=sh;
    sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow=g_hwnd;
    sd.SampleDesc.Count=1; sd.Windowed=TRUE; sd.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,
        nullptr,0,D3D11_SDK_VERSION,&sd,&g_swap,&g_dev,nullptr,&g_ctx))) return false;
    ID3D11Texture2D* back=nullptr;
    g_swap->GetBuffer(0,__uuidof(ID3D11Texture2D),(void**)&back);
    g_dev->CreateRenderTargetView(back,nullptr,&g_rtv); back->Release();
    ImGui::CreateContext();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev,g_ctx);
    ImGuiStyle& s=ImGui::GetStyle();
    s.WindowRounding=6.f; s.FrameRounding=4.f;
    s.Colors[ImGuiCol_WindowBg]=ImVec4(0.06f,0.06f,0.08f,0.95f);
    s.Colors[ImGuiCol_TitleBgActive]=ImVec4(0.14f,0.10f,0.20f,1.f);
    s.Colors[ImGuiCol_CheckMark]=ImVec4(0.2f,1.f,0.4f,1.f);
    s.Colors[ImGuiCol_SliderGrab]=ImVec4(0.2f,1.f,0.4f,1.f);
    return true;
}

// ============================ LOOP LEITURA ============================
static void ReadThread() {
    while (g_running && !g_moduleBase) {
        g_moduleBase = g_mem.ModuleBase(L"GameAssembly.dll");
        if (!g_moduleBase) g_moduleBase = g_mem.ModuleBase(L"UnityPlayer.dll");
        if (!g_moduleBase) { g_status="procurando modulo..."; Sleep(500); }
    }
    g_gameInst = LoadCache(g_moduleBase);
    if (g_gameInst && !ValidateGameInst(g_gameInst)) g_gameInst=0;
    while (g_running && !g_gameInst) {
        g_status="procurando GameInstance (scan)...";
        g_gameInst = FindGameInst(g_moduleBase);
        if (g_gameInst) SaveCache(g_moduleBase, g_gameInst);
        else Sleep(1000);
    }
    g_status="GameInstance OK";
    bool fh=false, fv=false;
    while (g_running) {
        uintptr_t game = g_mem.Read<uintptr_t>(g_gameInst);
        if (game) {
            uintptr_t match = g_mem.Read<uintptr_t>(game + Off::GameMatch);
            if (match) {
                uintptr_t list = g_mem.Read<uintptr_t>(match + Off::MatchEntities);
                uintptr_t local = g_mem.Read<uintptr_t>(match + Off::MatchLocalPlayer);
                g_localPlayer = local;
                if (local) {
                    uintptr_t lt = g_mem.Read<uintptr_t>(local + Off::PlayerCachedTrans);
                    if (lt) { uintptr_t lp = g_mem.Read<uintptr_t>(lt + Off::TransformMatrix);
                              if (lp) g_localOrigin = g_mem.Read<Vec3>(lp); }
                    g_myTeam = g_mem.Read<int>(local + Off::PlayerTeam);
                    if (!fh) { g_healthOff = FindHealthOff(local); fh = g_healthOff!=0; }
                    if (!fv) { g_viewOff = FindViewOff(local); fv = g_viewOff!=0; }
                    if (fv) {
                        uintptr_t cam = g_mem.Read<uintptr_t>(local + Off::PlayerFollowCamera);
                        if (cam) { uintptr_t tr = g_mem.Read<uintptr_t>(cam + Off::CameraMainTrans);
                                   if (tr) g_localAng = g_mem.Read<Vec3>(tr + g_viewOff); }
                    }
                }
                if (list) {
                    uintptr_t arr = g_mem.Read<uintptr_t>(list + Off::ListItemsArray);
                    int count = g_mem.Read<int>(list + Off::ListItemsCount);
                    std::vector<Player> tmp;
                    for (int i=0; i<count && i<200; ++i) {
                        uintptr_t p = g_mem.Read<uintptr_t>(arr + Off::ListArrayData + i*8);
                        Player pl{};
                        if (ReadPlayer(p, g_myTeam, pl)) {
                            uintptr_t pool = g_mem.Read<uintptr_t>(p + Off::PlayerDataPool);
                            if (pool && fh) pl.health = g_mem.Read<int>(pool + g_healthOff);
                            tmp.push_back(pl);
                        }
                    }
                    g_players.swap(tmp); g_ready = true;
                }
            }
        }
        if (g_ready && fv) RunAimbot(g_localOrigin, g_localAng);
        Sleep(8);
    }
}

// ============================ RENDER ============================
static void RenderFrame() {
    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
    int sw=GetSystemMetrics(SM_CXSCREEN), sh=GetSystemMetrics(SM_CYSCREEN);
    if (cfg.espMaster && g_ready) DrawESP(ImGui::GetBackgroundDrawList(), g_view, sw, sh);
    ImGui::SetNextWindowSize(ImVec2(640,460),ImGuiCond_FirstUseEver);
    ImGui::Begin("FF EXTERNAL PANEL",nullptr,ImGuiWindowFlags_NoCollapse);
    ImGui::BeginChild("left",ImVec2(300,0),true);
    ImGui::TextColored(ImVec4(0,1,0.3f,1),"ESP"); ImGui::Separator();
    ImGui::Checkbox("ESP Master",&cfg.espMaster);
    ImGui::Checkbox("Box",&cfg.espBox);
    ImGui::Checkbox("Skeleton",&cfg.espSkel);
    ImGui::Checkbox("Health",&cfg.espHealth);
    ImGui::Checkbox("Name",&cfg.espName);
    ImGui::Checkbox("Distance",&cfg.espDist);
    ImGui::Checkbox("Head Dot",&cfg.espHeadDot);
    ImGui::Checkbox("Line",&cfg.espLine);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("right",ImVec2(0,0),true);
    ImGui::TextColored(ImVec4(1,0.3f,0.3f,1),"AIMBOT"); ImGui::Separator();
    ImGui::Checkbox("Aimbot",&cfg.aimEnabled);
    ImGui::Checkbox("Team Check",&cfg.aimTeamCheck);
    ImGui::SliderFloat("FOV",&cfg.fov,1.f,90.f,"%.0f");
    ImGui::SliderFloat("Smooth",&cfg.smooth,1.f,20.f,"%.1f");
    ImGui::SliderFloat("Max Dist",&cfg.maxDist,50.f,800.f,"%.0f");
    ImGui::SliderFloat("Sens",&cfg.sens,0.1f,3.f,"%.2f");
    const char* keys[]={"RMB","LMB","Shift","Alt"};
    ImGui::Combo("Key",&cfg.keyIdx,keys,4);
    ImGui::Separator();
    ImGui::TextColored(ImVec4(1,0.6f,0.2f,1),"BURST");
    ImGui::Checkbox("Burst Mode",&cfg.burstMode);
    if (cfg.burstMode) {
        ImGui::SliderInt("Tiros por alvo",&cfg.burstCount,1,20);
        ImGui::SliderInt("Intervalo (ms)",&cfg.shotIntervalMs,20,300);
        ImGui::SliderInt("Cooldown (ms)",&cfg.cooldownMs,50,1000);
        ImGui::SliderFloat("Gatilho (graus)",&cfg.triggerAngle,0.5f,10.f,"%.1f");
    }
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(1,0.7f,0.2f,1),"STATUS");
    ImGui::Text("Estado: %s", g_status.c_str());
    ImGui::Text("GameInstance: 0x%llX",(unsigned long long)g_gameInst);
    ImGui::Text("Health off: 0x%llX  View off: 0x%llX",
        (unsigned long long)g_healthOff,(unsigned long long)g_viewOff);
    ImGui::Text("Players: %d  Ang: %.1f / %.1f",(int)g_players.size(),g_localAng.x,g_localAng.y);
    ImGui::End();
    ImGui::Render();
    const float clear[4]={0,0,0,0};
    g_ctx->OMSetRenderTargets(1,&g_rtv,nullptr);
    g_ctx->ClearRenderTargetView(g_rtv,clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_swap->Present(0,0);
}

// ============================ JANELA DE KEY ============================
static std::wstring ShowKeyPrompt() {
    static HWND s_edit = nullptr;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        switch (m) {
            case WM_CREATE: {
                CreateWindowW(L"STATIC", L"Digite sua key de acesso:",
                    WS_CHILD|WS_VISIBLE, 20, 12, 320, 20, h, nullptr, nullptr, nullptr);
                s_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                    WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
                    20, 38, 320, 26, h, (HMENU)1, nullptr, nullptr);
                CreateWindowW(L"BUTTON", L"Entrar",
                    WS_CHILD|WS_VISIBLE|BS_DEFPUSHBUTTON,
                    240, 76, 100, 28, h, (HMENU)2, nullptr, nullptr);
                SetFocus(s_edit);
                return 0;
            }
            case WM_COMMAND:
                if (LOWORD(w) == 2) {
                    wchar_t out[64] = L"";
                    GetWindowTextW(s_edit, out, 64);
                    SetWindowTextW(h, out);
                    DestroyWindow(h);
                }
                return 0;
            case WM_CLOSE:
                DestroyWindow(h);
                return 0;
        }
        return DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KeyDlg";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE+1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"KeyDlg", L"FF External - Ativacao",
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,
        (GetSystemMetrics(SM_CXSCREEN)-360)/2,
        (GetSystemMetrics(SM_CYSCREEN)-140)/2,
        360, 145, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    while (IsWindow(h) && GetMessageW(&msg,nullptr,0,0)) {
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    wchar_t result[64] = L"";
    GetWindowTextW(h, result, 64);
    return result;
}

// ============================ ENTRY ============================
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    std::wstring key = ShowKeyPrompt();
    if (key.empty() || !CheckKey(key)) {
        MessageBoxW(nullptr, L"Key invalida. Acesso negado.", L"FF External",
                    MB_ICONERROR|MB_OK);
        return 1;
    }
    std::wstring proc;
    while (proc.empty()) { proc = FindGameProcess(); if (proc.empty()) Sleep(500); }
    if (!g_mem.Attach(proc)) return 1;
    if (!InitOverlay()) return 1;
    std::thread reader(ReadThread);
    while (g_running) {
        MSG msg;
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        if (GetAsyncKeyState(VK_END)&1) break;
        RenderFrame();
        Sleep(1);
    }
    g_running=false; reader.join(); g_mem.Detach();
    return 0;
}