// ConvictionSplitscreen - Ultimate ASI Loader plugin for Splinter Cell: Conviction (PC, Conviction_game.exe retail
// 1.04 and Ubisoft Connect 2015; addresses in comments are retail).
// Local two-player split screen in one game, built on the Xbox 360 split-screen code still in the exe.
//
// Session: the pre-game menu manager's split flags (mgr+0x2F8 split, +0x300 solo) are set by
// "InitMPConnection TYPE=SPLIT" and cleared by UnInit / another InitMPConnection. A wrapper on its command
// handler (vtbl +0x2C) starts the session when they turn on: player 2's profile is signed in to slot 1
// (pm+0x234), and the first viewport gets a real second UInput at vp+0x60, made the way the UViewport ctor
// makes its own. The game's lobby commands then work as on the 360. GetConnectionTypes gets the
// "SplitScreen" entry (id 2).
//
// Input: every UInput gets a virtual pad id = its player (0 / 1), so profile, PEC and lobby code see the
// 360 layout. XInputGetState / SetState (IAT) map the virtual id to the configured XInput user (none for
// keyboard and mouse). The pad gate 0x8F0009 passes for split players while the game window is
// foreground (stub keeps every register but eax). Rumble follows the viewport, not the main pad.
// Keyboard and mouse stay with the first viewport (player 1). In game the lobby's second input sits out.
//
// Layout: the game's halving (0x798577) is replaced by an absolute layout from the window client size,
// side by side or top / bottom, re-applied when the window size changes. FOV multiplier and the menu
// width doubling follow the layout; the Flash size is set back to the whole client after every resize.
// The split URL flag is kept for co-op maps loaded during a session.
//
// HUD: side by side keeps the game's split HUD movies. Top / bottom loads the full-screen co-op HUD for
// both players instead (the split movies draw a divider down the middle) and moves its clips into each
// player's half: anchored left / centre / right, scaled to fit. Markers are left alone (they are placed
// in screen space). Prompt width arrays are cleared before the game refills them. Prompt glyphs follow
// each player's device (player 2 always a pad).
//
// Offline only: nothing acts while the net flag 0x142DFC4 is set. Steps aside if another installed mod's
// split screen is on. Every site is checked against its bytes first.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <share.h>
#include <math.h>
#include <ctype.h>
#include "scc.h"

using scc::g_log;
using scc::g_ini;
using scc::OpenLog;
using scc::Log;
using scc::ReadFloat;
using scc::Trim;
using scc::CheckBytes;
using scc::WriteCode;
using scc::WriteCodeAtomic;
using scc::PatchSlot;
using scc::GameIsForeground;

// Read by the naked stubs.
static volatile BYTE s_gate = 0;   // a split player's ReadInput is running
static volatile BYTE s_focus = 0;  // the game window is foreground
static DWORD s_connBack = scc::VA(0x00D7E841, 0x00D7E4F6);
static DWORD s_connPush = scc::VA(0x011ADAD4, 0x011ADCFC);  // the instruction the hook replaced pushes this

static void __cdecl AddSplitType(BYTE* ebp);

namespace {

// ---------------------------------------------------------------------------------------------
// Addresses: scc::VA(retail 1.04, Ubisoft Connect 2015); 0 on any other build (nothing installs).
// Byte patterns with an absolute address in them: Pick(retail, Ubisoft Connect).
// ---------------------------------------------------------------------------------------------
using scc::VA;
const bool kUbi = scc::GameBuild() == scc::BUILD_UBI2015;
const char* Pick(const char* retail, const char* ubi) { return kUbi ? ubi : retail; }

const DWORD FN_GetEngine = VA(0x00792C63, 0x00792ECC);
const DWORD G_NetFlag = VA(0x0142DFC4, 0x0142F084);
const DWORD G_Session = VA(0x0142DFB8, 0x0142F078);
const DWORD FN_SessionGetInt = VA(0x00845154, 0x00845338);   // thiscall(session, idx)
const DWORD G_Warn = VA(0x01265ED8, 0x01266F78);
const DWORD FN_TransientPkg = VA(0x004489DE, 0x004492DA);
const DWORD FN_ConstructObject = VA(0x0044D2AC, 0x0044DB07); // cdecl(class, outer, name, flags, template, err, root)
const DWORD FN_ArrayAdd = VA(0x00457A2D, 0x0046001D);        // thiscall(TArray*, const DWORD*)
const DWORD FN_ArrayRemove = VA(0x00824DB6, 0x00547B5B);     // thiscall(TArray*, void**)
const DWORD FN_StrCtorA = VA(0x0040C571, 0x0040C7B3);        // FString(const char*)
const DWORD FN_StrCtorW = VA(0x0040C356, 0x0040CA79);        // FString(const wchar_t*)
const DWORD FN_StrDtor = VA(0x0040C431, 0x0040CB0B);
const DWORD FN_StrEmpty = VA(0x0040C412, 0x0040CAEC);
const DWORD FN_StrAssign = VA(0x0040D35D, 0x0040DCC3);       // FString = const char*
const DWORD FN_StrArrayAdd = VA(0x00444F8B, 0x0044586A);     // TArray<FString>::AddItem
const DWORD FN_Localize = VA(0x00445AEA, 0x004463C9);        // cdecl(section, key, package, 0, 0) -> wchar_t*
const DWORD FN_GetProfile = VA(0x00790A89, 0x00790CD8);      // thiscall(pm, slot)
const DWORD FN_Resize = VA(0x00849ACC, 0x00849CC5);          // thiscall(vp, w, h, flags, -1)
const DWORD FN_IsEntryUrl = VA(0x00872422, 0x00872688);      // thiscall(url)

const DWORD VT_PreGameMgr = VA(0x011ACE64, 0x011AD08C);
constexpr DWORD SLOT_Command = 0x2C;
const DWORD FN_Command = VA(0x00D7C2EA, 0x00D7BF9F);
// FlashMenu3DManager (RTTI .?AVFlashMenu3DManager@@, the front end's `menu` map manager, factory type 4)
// derives from the pre-game manager, overrides the command handler (+0x2C) and calls the base handler
// directly (call rel32 at +0x3E), so the base slot never sees its commands and no session would start.
// Ubisoft Connect 2015 only for now: the retail vtable is not mapped (0 = not hooked there).
const DWORD VT_Menu3DMgr = VA(0, 0x011AE974);
const DWORD FN_Command3D = VA(0, 0x00D80B79);
constexpr DWORD OFF_Command3DBaseCall = 0x3E;
constexpr const char* RTTI_Menu3DMgr = ".?AVFlashMenu3DManager@@";
const DWORD VT_WinViewport = VA(0x010EAB3C, 0x010EAB14);
constexpr DWORD SLOT_Rumble = 0x60, SLOT_ReadInput = 0x68, SLOT_AssignPad = 0xD0;
const DWORD FN_Rumble = VA(0x008EFD29, 0x008F0330);
const DWORD FN_ReadInput = VA(0x008F0A90, 0x008F1097);
const DWORD FN_AssignPad = VA(0x008EFE6D, 0x008F0474);
const DWORD FN_PadGate = VA(0x008F0009, 0x008F0610);
const DWORD CALL_DIPoll = VA(0x008F0BB7, 0x008F11BE), FN_DIPoll = VA(0x008EFE88, 0x008F048F);
const DWORD CALL_Layout = VA(0x007A187A, 0x007A1DA2), FN_Layout = VA(0x00798577, 0x00798AB7);
const DWORD CALL_HasSplit = VA(0x007A083F, 0x007A0D67), FN_HasOption = VA(0x00871DFB, 0x00872061);
const DWORD CALL_Fov1 = VA(0x005B3312, 0x005B34C6), CALL_Fov2 = VA(0x005BA3F4, 0x005BA5B3);
const DWORD FN_SplitFov = VA(0x0051AF67, 0x0051B634);
const DWORD SITE_ConnTypes = VA(0x00D7E83C, 0x00D7E4F1);
const DWORD SITE_MenuWidth = VA(0x00858E1D, 0x0085908A);     // shl dword ptr [esi+4],1 (menu width x2 in split)
const DWORD IAT_XGetState = VA(0x00F29B20, 0x00F29B24), IAT_XSetState = VA(0x00F29B24, 0x00F29B28);
const DWORD FN_FlashLock = VA(0x0085830D, 0x00858583), FN_FlashUnlock = VA(0x00858342, 0x008585B8);
const DWORD FN_FlashRefit = VA(0x008590E2, 0x0085934F);
const DWORD CALL_VpLoop = VA(0x00858F12, 0x0085917F), CALL_VpOne = VA(0x00858FB8, 0x00859225);
const DWORD FN_GViewport = VA(0x00858264, 0x008584DA);
const DWORD SITE_HudPath1 = VA(0x00D838D1, 0x00D835FB), SITE_HudPath2 = VA(0x00D83915, 0x00D8363F);  // push of the split HUD movie paths
const DWORD STR_HudSplit1 = VA(0x011AED88, 0x011AEFB0), STR_HudSplit2 = VA(0x011AED6C, 0x011AEF94);
const DWORD STR_HudMulti = VA(0x011AEDA4, 0x011AEFCC);
const DWORD SITE_PromptWidths = VA(0x00DA3E2D, 0x00DA3D9B), BACK_PromptWidths = VA(0x00DA3E32, 0x00DA3DA0);
const DWORD FN_ProfileSettings = VA(0x00790FEE, 0x0079123D);  // thiscall(pm): player 1's settings, +0x10 use controller
const DWORD VT_MainHud = VA(0x011B42D4, 0x011B44FC);
const DWORD VT_ProfileMgr = VA(0x00F3BD9C, 0x00F3BDBC), FN_SignIn = VA(0x00414EE5, 0x004152CE);
const DWORD SITE_InputCtor = VA(0x0084AC4D, 0x0084AE33);      // UViewport ctor: input class stored, warn device pushed
const DWORD SITE_GateCall1 = VA(0x008F0B7A, 0x008F1181), SITE_GateCall2 = VA(0x008F108E, 0x008F1695);

const DWORD G_PadIsXInput = VA(0x01430E34, 0x01431EFC);      // DWORD[2]
const DWORD G_PadDevice = VA(0x01430E28, 0x01431EF0);        // IDirectInputDevice8*[2]
const DWORD G_PadAcquired = VA(0x01430E18, 0x01431EE0);      // BYTE[2]

// Engine / viewport / profile fields
constexpr DWORD E_Client = 0x44, E_Flags = 0x1FC, E_Vp2 = 0x210;
constexpr DWORD E_IsSplit = 0x118, E_ProfileMgr = 0x1F0;
constexpr DWORD CL_Viewports = 0x2C, CL_NewViewport = 0x7C;
constexpr DWORD VP_InputClass = 0x54, VP_Input = 0x58, VP_Input2 = 0x60, VP_Inputs = 0x64;
constexpr DWORD VP_SizeX = 0xD8, VP_SizeY = 0xDC, VP_OrgX = 0xE8, VP_OrgY = 0xEC, VP_FullX = 0xF0, VP_FullY = 0xF4;
constexpr DWORD VP_Window = 0x3F4;
constexpr DWORD VF_VpIsFull = 0x8C, VF_VpResize = 0x90, VF_VpRemoveInput2 = 0xE4, VF_VpInit2 = 0xE8;
constexpr DWORD VF_InGetId = 0xA4, VF_InSetId = 0xA8, VF_InInit = 0x60;
constexpr DWORD VF_SignIn = 0x14;
constexpr DWORD PM_Slot1 = 0x230, PM_Slot2 = 0x234;
constexpr DWORD MGR_Split = 0x2F8, MGR_Solo = 0x300;
constexpr DWORD CAM_NoSplitFov = 0x25AD8;
constexpr DWORD E_FlashMgr = 0x58, VP_FlashMgr = 0x7C, FM_W = 4, FM_H = 8;
constexpr DWORD HUD_IsP2 = 0x90, HUD_Split = 0x94, HUD_Vp = 0xBC, EL_Hud = 0x38;
constexpr DWORD MV_Path = 0x04, MV_View = 0x28, MV_Owners = 0x58;
constexpr DWORD GFX_SetVar = 0x2C, GFX_GetVar = 0x30;
constexpr DWORD PS_UseController = 0x10;

constexpr WORD XB_Start = 0x0010;

// ---------------------------------------------------------------------------------------------
// Memory helpers
// ---------------------------------------------------------------------------------------------
inline DWORD U32(const void* p, DWORD off) { return *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(p) + off); }
inline BYTE* PTR(const void* p, DWORD off) { return reinterpret_cast<BYTE*>(U32(p, off)); }
inline DWORD& R32(void* p, DWORD off) { return *reinterpret_cast<DWORD*>(static_cast<BYTE*>(p) + off); }
inline void* VF(const void* obj, DWORD off) { return reinterpret_cast<void*>(U32(PTR(obj, 0), off)); }

struct FStr {  // FString (0x14 bytes); padded
    DWORD d[8];
};

// ---------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------
char g_dir[MAX_PATH];
bool g_enabled = true;
bool g_stepAside = false;
bool g_installed = false;

struct Cfg {
    bool horizontal = false;
    int pad[2] = {-1, 0};  // XInput user per player; -1 = keyboard and mouse
    char p2Name[64] = "Player2";
    bool p2Pause = true;
    float fov = 0.f;       // 0 = auto
    bool logMenu = true;
} g_cfg;

void ReadStr(const char* key, const char* def, char* out, DWORD n) {
    GetPrivateProfileStringA("Splitscreen", key, def, out, n, g_ini);
    Trim(out);
}

void LoadCfg(bool log) {
    char b[64];
    ReadStr("Layout", "Vertical", b, sizeof(b));
    g_cfg.horizontal = _stricmp(b, "Horizontal") == 0;
    ReadStr("Player1", "KBM", b, sizeof(b));
    int p1 = atoi(b);
    g_cfg.pad[0] = (p1 >= 1 && p1 <= 4) ? p1 - 1 : -1;
    ReadStr("Player2", "1", b, sizeof(b));
    int p2 = atoi(b);
    g_cfg.pad[1] = (p2 >= 1 && p2 <= 4) ? p2 - 1 : 0;
    ReadStr("Player2Profile", "Player2", g_cfg.p2Name, sizeof(g_cfg.p2Name));
    for (char* c = g_cfg.p2Name; *c; ++c)
        if (strchr("\\/:*?\"<>|@", *c)) *c = '_';
    if (!g_cfg.p2Name[0]) strcpy_s(g_cfg.p2Name, "Player2");
    g_cfg.p2Pause = GetPrivateProfileIntA("Splitscreen", "Player2Pause", 1, g_ini) != 0;
    g_cfg.fov = ReadFloat("Splitscreen", "FOVMultiplier", 0.f);
    if (g_cfg.fov < 0.f) g_cfg.fov = 0.f;
    if (g_cfg.fov > 3.f) g_cfg.fov = 3.f;
    g_cfg.logMenu = GetPrivateProfileIntA("Splitscreen", "LogMenu", 1, g_ini) != 0;
    if (log)
        Log("Settings: Layout=%s Player1=%s%d Player2=pad %d Player2Profile=%s Player2Pause=%d FOVMultiplier=%.2f",
            g_cfg.horizontal ? "Horizontal" : "Vertical", g_cfg.pad[0] < 0 ? "KBM/" : "pad ", g_cfg.pad[0] + 1,
            g_cfg.pad[1] + 1, g_cfg.p2Name, g_cfg.p2Pause, g_cfg.fov);
    if (log && g_cfg.pad[0] == g_cfg.pad[1]) Log("Warning: both players use controller %d", g_cfg.pad[1] + 1);
}

// ---------------------------------------------------------------------------------------------
// Engine access
// ---------------------------------------------------------------------------------------------
using PtrFn = BYTE*(__cdecl*)();
using ThisPtrFn = BYTE*(__fastcall*)(void*, void*);
using ThisIntFn = int(__fastcall*)(void*, void*);
using ThisVoidFn = void(__fastcall*)(void*, void*);

BYTE* Engine() { return reinterpret_cast<PtrFn>(FN_GetEngine)(); }
bool Net() { return *reinterpret_cast<volatile DWORD*>(G_NetFlag) != 0; }
BYTE* Vp1(BYTE* e) {
    BYTE* cl = PTR(e, E_Client);
    if (!cl || static_cast<int>(U32(cl, CL_Viewports + 4)) <= 0) return nullptr;
    return PTR(PTR(cl, CL_Viewports), 0);
}
BYTE* Vp2(BYTE* e) { return PTR(e, E_Vp2); }
bool SplitFlag(BYTE* e) { return (U32(e, E_Flags) & 0x100) != 0; }
BYTE* ProfileMgr(BYTE* e) { return reinterpret_cast<ThisPtrFn>(VF(e, E_ProfileMgr))(e, nullptr); }

int GetId(BYTE* in) { return reinterpret_cast<ThisIntFn>(VF(in, VF_InGetId))(in, nullptr); }
void SetId(BYTE* in, int id) {
    if (in && GetId(in) != id) reinterpret_cast<void(__fastcall*)(void*, void*, int)>(VF(in, VF_InSetId))(in, nullptr, id);
}

int SessionMode() {
    BYTE* s = PTR(reinterpret_cast<void*>(G_Session), 0);
    if (!s || !PTR(s, 0x28)) return -1;
    return reinterpret_cast<int(__fastcall*)(void*, void*, int)>(FN_SessionGetInt)(s, nullptr, 3);
}

HWND GameWindow(BYTE* vp) {
    BYTE* w = vp ? PTR(vp, VP_Window) : nullptr;
    return w ? reinterpret_cast<HWND>(PTR(w, 4)) : nullptr;
}

// ---------------------------------------------------------------------------------------------
// State (game thread only)
// ---------------------------------------------------------------------------------------------
bool g_session = false;   // between InitMPConnection TYPE=SPLIT and its end
bool g_endPending = false;
BYTE* g_mgr = nullptr;    // the pre-game manager seen last
bool g_inGame = false;    // a split map with two viewports
bool g_tablesSaved = false;
DWORD g_savedXI[2];
BYTE g_savedAcq[2];
bool g_relayout = false;
bool g_splitApplied = false;  // our layout shrank vp1
volatile int g_rumbleRole = -1;
bool g_p2StartPrev = false;
int g_menuLines = 0;

bool Active(BYTE* e) {
    return g_installed && e && !Net() && (g_session || (SplitFlag(e) && Vp2(e)));
}

void SaveTables() {
    if (g_tablesSaved) return;
    for (int i = 0; i < 2; ++i) {
        g_savedXI[i] = *reinterpret_cast<DWORD*>(G_PadIsXInput + 4 * i);
        g_savedAcq[i] = *reinterpret_cast<BYTE*>(G_PadAcquired + i);
    }
    g_tablesSaved = true;
}

// Both virtual pad ids read through XInput; a slot without a DirectInput device must never be unacquired.
void PrepTables(int role) {
    SaveTables();
    *reinterpret_cast<DWORD*>(G_PadIsXInput + 4 * role) = 1;
    if (!U32(reinterpret_cast<void*>(G_PadDevice + 4 * role), 0)) *reinterpret_cast<BYTE*>(G_PadAcquired + role) = 0;
}

void RestoreTables() {
    if (!g_tablesSaved) return;
    for (int i = 0; i < 2; ++i) {
        *reinterpret_cast<DWORD*>(G_PadIsXInput + 4 * i) = g_savedXI[i];
        if (U32(reinterpret_cast<void*>(G_PadDevice + 4 * i), 0)) *reinterpret_cast<BYTE*>(G_PadAcquired + i) = g_savedAcq[i];
    }
    g_tablesSaved = false;
}

// ---------------------------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------------------------
bool CreateSecondInput(BYTE* vp) {
    if (PTR(vp, VP_Input2)) return true;
    void* cls = PTR(vp, VP_InputClass);
    if (!cls) return false;
    void* outer = reinterpret_cast<void*(__cdecl*)()>(FN_TransientPkg)();
    using CtorFn = BYTE*(__cdecl*)(void*, void*, DWORD, DWORD, DWORD, void*, DWORD);
    BYTE* in = reinterpret_cast<CtorFn>(FN_ConstructObject)(cls, outer, 0, 0, 0, PTR(reinterpret_cast<void*>(G_Warn), 0), 0);
    if (!in) return false;
    R32(vp, VP_Input2) = reinterpret_cast<DWORD>(in);
    DWORD item = reinterpret_cast<DWORD>(in);
    reinterpret_cast<void(__fastcall*)(void*, void*, const DWORD*)>(FN_ArrayAdd)(vp + VP_Inputs, nullptr, &item);
    reinterpret_cast<void(__fastcall*)(void*, void*, void*)>(VF(in, VF_InInit))(in, nullptr, vp);
    return true;
}

void SignInPlayer2(BYTE* pm) {
    FStr name{};
    reinterpret_cast<void(__fastcall*)(void*, void*, const char*)>(FN_StrCtorA)(&name, nullptr, g_cfg.p2Name);
    reinterpret_cast<int(__fastcall*)(void*, void*, void*, int, int)>(VF(pm, VF_SignIn))(pm, nullptr, &name, 1, 0);
    reinterpret_cast<ThisVoidFn>(FN_StrDtor)(&name, nullptr);
    // Written directly: pm vtbl+0x17C would also re-sign-in player 1 from disk.
    R32(pm, PM_Slot2) = 1;
    BYTE* prof = reinterpret_cast<BYTE*(__fastcall*)(void*, void*, int)>(FN_GetProfile)(pm, nullptr, 1);
    Log("Player 2 profile \"%s\" signed in to slot 1 (%s); player 1 slot %d", g_cfg.p2Name,
        prof ? "ok" : "MISSING", static_cast<int>(U32(pm, PM_Slot1)));
}

// Player 2's lobby input lives only while a front-end map is loaded. Kept across a split match, it was
// destroyed by the engine during the map loads (which step is not known; its vp+0x64 entry was nulled,
// +0x60 was left pointing at the freed object), and the next menu bound its actions there
// (0x88C7AB -> 0x854CFD): a crash on return to the menu. So it is detached at every LoadMap during a
// session and made again by the next front-end menu command. DropStaleLobbyInput catches a kill at any
// other time: a destroyed input is still at +0x60 but no longer in +0x64.
void AttachLobbyInput(BYTE* e, const char* why) {
    BYTE* v1 = Vp1(e);
    if (!v1) {
        Log("No viewport; player 2 has no lobby input");
        return;
    }
    if (!CreateSecondInput(v1)) Log("Could not create player 2's input");
    SetId(PTR(v1, VP_Input), 0);
    SetId(PTR(v1, VP_Input + 4), 0);
    SetId(PTR(v1, VP_Input2), 1);
    Log("Lobby inputs (%s): player 1 %p, player 2 %p", why, PTR(v1, VP_Input), PTR(v1, VP_Input2));
}

// vp1+0x60 set but absent from the inputs array: the engine destroyed it. Pointer compares only (never
// dereferences it); clears +0x60 so the re-attach below makes a new one.
void DropStaleLobbyInput(BYTE* e, const char* where) {
    BYTE* v1 = e ? Vp1(e) : nullptr;
    DWORD in = v1 ? U32(v1, VP_Input2) : 0;
    if (!in) return;
    const DWORD* items = reinterpret_cast<const DWORD*>(PTR(v1, VP_Inputs));
    int n = static_cast<int>(U32(v1, VP_Inputs + 4));
    for (int i = 0; items && i < n; ++i)
        if (items[i] == in) return;
    R32(v1, VP_Input2) = 0;
    Log("Lobby input %08lX was destroyed by the game (%s); dropped", in, where);
}

// Drops vp1's second input without the game's vtbl+0xE4 (that also signs player 2 out): out of the inputs
// array and +0x60, so nothing keeps a pointer once the map load frees it.
void DetachLobbyInput(BYTE* e) {
    BYTE* v1 = e ? Vp1(e) : nullptr;
    BYTE* in = v1 ? PTR(v1, VP_Input2) : nullptr;
    if (!in) return;
    reinterpret_cast<int(__fastcall*)(void*, void*, void*)>(FN_ArrayRemove)(v1 + VP_Inputs, nullptr, v1 + VP_Input2);
    R32(v1, VP_Input2) = 0;
    Log("Lobby input %p detached for the map load", in);
}

void StartSession(BYTE* e) {
    if (Net()) {
        Log("Split session refused: networked session");
        return;
    }
    g_session = true;
    g_endPending = false;
    Log("Split session started");
    if (BYTE* pm = ProfileMgr(e)) SignInPlayer2(pm);
    AttachLobbyInput(e, "session start");
}

void EndSession(BYTE* e, const char* why) {
    DropStaleLobbyInput(e, "session end");
    g_session = false;
    g_endPending = false;
    Log("Split session ended (%s)", why);
    BYTE* v1 = Vp1(e);
    if (v1 && PTR(v1, VP_Input2)) reinterpret_cast<ThisVoidFn>(VF(v1, VF_VpRemoveInput2))(v1, nullptr);  // game's own; clears pm+0x234
    if (BYTE* pm = ProfileMgr(e)) R32(pm, PM_Slot2) = static_cast<DWORD>(-1);
    if (v1) {
        SetId(PTR(v1, VP_Input), -1);
        SetId(PTR(v1, VP_Input + 4), -1);
    }
    if (BYTE* v2 = Vp2(e)) SetId(PTR(v2, VP_Input), -1);
    RestoreTables();
    g_inGame = false;
}

// ---------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------
void FullSize(BYTE* v1, int* w, int* h) {
    RECT r{};
    HWND hw = GameWindow(v1);
    if (hw && GetClientRect(hw, &r) && r.right > 0 && r.bottom > 0) {
        *w = r.right;
        *h = r.bottom;
    } else if (static_cast<int>(U32(v1, VP_FullX)) > 0 && static_cast<int>(U32(v1, VP_FullY)) > 0) {
        *w = static_cast<int>(U32(v1, VP_FullX));
        *h = static_cast<int>(U32(v1, VP_FullY));
    } else {
        *w = static_cast<int>(U32(v1, VP_SizeX));
        *h = static_cast<int>(U32(v1, VP_SizeY));
    }
}

struct Rects {
    int x1, y1, w1, h1, x2, y2, w2, h2;
};

Rects Compute(int w, int h) {
    if (g_cfg.horizontal) return {0, 0, w, h / 2, 0, h / 2, w, h - h / 2};
    return {0, 0, w / 2, h, w / 2, 0, w - w / 2, h};
}

void Resize(BYTE* vp, DWORD flags, int w, int h) {
    reinterpret_cast<void(__fastcall*)(void*, void*, DWORD, int, int)>(VF(vp, VF_VpResize))(vp, nullptr, flags, w, h);
}

bool IsFull(BYTE* vp) { return reinterpret_cast<ThisIntFn>(VF(vp, VF_VpIsFull))(vp, nullptr) != 0; }

// A viewport resize sets the Flash size to that viewport's own size; split HUDs are laid out on the whole
// client (0x858DCD doubles one side), so put that back and refit the movies.
bool g_flashOk = false;
void FitFlash(BYTE* e, BYTE* v1, int w, int h) {
    if (!g_flashOk) return;
    BYTE* m = PTR(v1, VP_FlashMgr);
    if (!m) m = PTR(e, E_FlashMgr);
    if (!m) return;
    reinterpret_cast<int(__fastcall*)(void*, void*, int)>(FN_FlashLock)(m, nullptr, 1);
    R32(m, FM_W) = static_cast<DWORD>(w);
    R32(m, FM_H) = static_cast<DWORD>(h);
    reinterpret_cast<ThisVoidFn>(FN_FlashRefit)(m, nullptr);
    reinterpret_cast<ThisVoidFn>(FN_FlashUnlock)(m, nullptr);
}

// Top / bottom: both split HUD objects load the full-screen co-op movie (read at HUD creation).
bool g_hudPathsOk = false;
bool g_hudMulti = false;
void SetHudPaths() {
    bool want = g_cfg.horizontal;
    if (!g_hudPathsOk || want == g_hudMulti) return;
    BYTE a[5] = {0x68}, b[5] = {0x68};
    *reinterpret_cast<DWORD*>(a + 1) = want ? STR_HudMulti : STR_HudSplit1;
    *reinterpret_cast<DWORD*>(b + 1) = want ? STR_HudMulti : STR_HudSplit2;
    if (WriteCodeAtomic(SITE_HudPath1, a, 5) && WriteCodeAtomic(SITE_HudPath2, b, 5)) {
        g_hudMulti = want;
        Log("Split HUD movies: %s (from the next map)", want ? "full-screen co-op HUD, moved per player" : "the game's split HUDs");
    }
}

bool g_menuHorizontal = false;

void SetMenuWidthPatch() {
    bool want = g_cfg.horizontal;
    if (want == g_menuHorizontal) return;
    if (!CheckBytes(SITE_MenuWidth, want ? "D1 66 04" : "D1 66 08")) return;
    const BYTE b[3] = {0xD1, 0x66, static_cast<BYTE>(want ? 0x08 : 0x04)};
    if (WriteCodeAtomic(SITE_MenuWidth, b, 3)) {
        g_menuHorizontal = want;
        Log("Split menu size: %s doubled", want ? "height" : "width");
    }
}

void ApplySplit(BYTE* e, BYTE* v1, const char* why) {
    BYTE* cl = PTR(e, E_Client);
    BYTE* v2 = Vp2(e);
    if (!v2) {
        v2 = reinterpret_cast<BYTE*(__fastcall*)(void*, void*, DWORD)>(VF(cl, CL_NewViewport))(cl, nullptr, 0);
        if (!v2) {
            Log("Could not create the second viewport");
            return;
        }
        R32(e, E_Vp2) = reinterpret_cast<DWORD>(v2);
        reinterpret_cast<void(__fastcall*)(void*, void*, const char*)>(FN_StrAssign)(v2 + 0x8C, nullptr, "");
        R32(v2, 0x80) = 0;
        R32(v2, VP_OrgX) = R32(v2, VP_OrgY) = R32(v2, VP_SizeX) = R32(v2, VP_SizeY) = 0;
        R32(v2, 0x2A4) = 1;
        reinterpret_cast<ThisVoidFn>(VF(v2, VF_VpInit2))(v2, nullptr);
        Log("Second viewport %p created", v2);
    }
    int w, h;
    FullSize(v1, &w, &h);
    Rects r = Compute(w, h);
    R32(v1, VP_FullX) = R32(v2, VP_FullX) = static_cast<DWORD>(w);
    R32(v1, VP_FullY) = R32(v2, VP_FullY) = static_cast<DWORD>(h);
    R32(v1, VP_OrgX) = static_cast<DWORD>(r.x1);
    R32(v1, VP_OrgY) = static_cast<DWORD>(r.y1);
    R32(v2, VP_OrgX) = static_cast<DWORD>(r.x2);
    R32(v2, VP_OrgY) = static_cast<DWORD>(r.y2);
    Resize(v2, 0x30, r.w2, r.h2);
    Resize(v1, (IsFull(v1) ? 1u : 0u) | 0x30, r.w1, r.h1);
    FitFlash(e, v1, w, h);
    g_splitApplied = true;
    g_relayout = false;
    Log("Layout (%s): %s %dx%d -> P1 %d,%d %dx%d, P2 %d,%d %dx%d", why, g_cfg.horizontal ? "top/bottom" : "side by side",
        w, h, r.x1, r.y1, r.w1, r.h1, r.x2, r.y2, r.w2, r.h2);
}

void ApplySingle(BYTE* e, BYTE* v1) {
    BYTE* cl = PTR(e, E_Client);
    bool had2 = Vp2(e) != nullptr;
    if (had2) {
        reinterpret_cast<int(__fastcall*)(void*, void*, void*)>(FN_ArrayRemove)(cl + CL_Viewports, nullptr, e + E_Vp2);
        R32(e, E_Vp2) = 0;
    }
    if (!had2 && !g_splitApplied) return;
    int w, h;
    FullSize(v1, &w, &h);
    R32(v1, VP_OrgX) = R32(v1, VP_OrgY) = 0;
    reinterpret_cast<void(__fastcall*)(void*, void*, int, int, DWORD, int)>(FN_Resize)(v1, nullptr, w, h, IsFull(v1) ? 1u : 0u, -1);
    FitFlash(e, v1, w, h);
    g_splitApplied = false;
    Log("Layout: single viewport %dx%d", w, h);
}

// Window or resolution changed while split: lay out again from the new size (checked on every read).
void EnsureLayout(BYTE* e, BYTE* v1, BYTE* v2) {
    int w, h;
    FullSize(v1, &w, &h);
    Rects r = Compute(w, h);
    if (g_relayout || static_cast<int>(U32(v1, VP_SizeX)) != r.w1 || static_cast<int>(U32(v1, VP_SizeY)) != r.h1 ||
        static_cast<int>(U32(v2, VP_SizeX)) != r.w2 || static_cast<int>(U32(v2, VP_SizeY)) != r.h2 ||
        static_cast<int>(U32(v2, VP_OrgX)) != r.x2 || static_cast<int>(U32(v2, VP_OrgY)) != r.y2)
        ApplySplit(e, v1, "size changed");
}

using LayoutFn = void(__fastcall*)(void*, void*);
LayoutFn g_origLayout = nullptr;

void __fastcall Hook_Layout(BYTE* e, void* edx) {
    if (!g_installed) return g_origLayout(e, edx);
    __try {
        BYTE* v1 = Vp1(e);
        if (!v1) return;
        DropStaleLobbyInput(e, "map layout");
        SetMenuWidthPatch();
        SetHudPaths();
        if (SplitFlag(e)) ApplySplit(e, v1, "map load");
        else ApplySingle(e, v1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Layout faulted (%08lX)", GetExceptionCode());
    }
}

// ---------------------------------------------------------------------------------------------
// Split URL flag at LoadMap: kept for co-op maps loaded during a session
// ---------------------------------------------------------------------------------------------
using HasOptFn = int(__fastcall*)(void*, void*, const char*);
HasOptFn g_origHasOpt = nullptr;

int __fastcall Hook_HasSplit(BYTE* url, void* edx, const char* opt) {
    int r = g_origHasOpt(url, edx, opt);
    if (!g_installed || !g_session) return r;
    __try {
        DetachLobbyInput(Engine());  // early in LoadMap, before the old level is unloaded
        bool entry = reinterpret_cast<ThisIntFn>(FN_IsEntryUrl)(url, nullptr) != 0;
        if (entry) return r;
        int mode = SessionMode();
        if (Net()) {
            g_endPending = true;
            return r;
        }
        if (mode == 0) {
            Log("Story map during a split session: loaded without split");
            g_endPending = true;
            return 0;
        }
        if (!r) {
            Log("Split kept for this map (mode %d)", mode);
            return 1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// Pre-game menu commands
// ---------------------------------------------------------------------------------------------
using CmdFn = int(__fastcall*)(void*, void*, const char*, const char*, int);
CmdFn g_origCmd = nullptr;    // CFlashMenuPreGameManager +0x2C
CmdFn g_origCmd3D = nullptr;  // FlashMenu3DManager +0x2C (calls the base handler itself, not through the slot)

void LogCmd(const char* cmd, const char* args) {
    if (!g_cfg.logMenu || g_menuLines >= 3000) return;
    ++g_menuLines;
    __try {
        Log("Menu: %.60s %.80s", cmd ? cmd : "", args ? args : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Shared by both managers' command hooks; orig is the hooked class's own handler.
int CommandCommon(CmdFn orig, BYTE* mgr, void* edx, const char* cmd, const char* args, int x) {
    if (!g_installed) return orig(mgr, edx, cmd, args, x);
    if (g_session || g_cfg.logMenu) LogCmd(cmd, args);
    // A new pre-game manager (back from a split match): it starts with the split flags clear.
    if (mgr != g_mgr) {
        g_mgr = mgr;
        if (g_session && !R32(mgr, MGR_Split) && !R32(mgr, MGR_Solo)) {
            R32(mgr, MGR_Split) = R32(mgr, MGR_Solo) = 1;
            Log("New menu manager %p: split flags restored", mgr);
        }
    }
    // Back in the front end after a split map: player 2's lobby input again, before the menu binds it.
    if (g_session && g_enabled && !Net()) {
        __try {
            BYTE* e = Engine();
            DropStaleLobbyInput(e, "menu command");
            BYTE* v1 = e ? Vp1(e) : nullptr;
            if (v1 && !Vp2(e) && !PTR(v1, VP_Input2)) AttachLobbyInput(e, "back in the menu");
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("Lobby input faulted (%08lX)", GetExceptionCode());
        }
    }
    int res = orig(mgr, edx, cmd, args, x);
    __try {
        bool on = R32(mgr, MGR_Split) && R32(mgr, MGR_Solo);
        BYTE* e = Engine();
        if (e && g_enabled && on && !g_session) StartSession(e);
        else if (e && g_session && !R32(mgr, MGR_Split)) EndSession(e, "menu");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Session update faulted (%08lX)", GetExceptionCode());
    }
    return res;
}

int __fastcall Hook_Command(BYTE* mgr, void* edx, const char* cmd, const char* args, int x) {
    return CommandCommon(g_origCmd, mgr, edx, cmd, args, x);
}

int __fastcall Hook_Command3D(BYTE* mgr, void* edx, const char* cmd, const char* args, int x) {
    return CommandCommon(g_origCmd3D, mgr, edx, cmd, args, x);
}

// GetConnectionTypes without PLAYERMATCH: add id 2 "SplitScreen" after FindMatch / PlayWithFriends.
static_assert(sizeof(FStr) >= 0x14, "FString");
}  // namespace

static void __cdecl AddSplitType(BYTE* ebp) {
    if (!g_installed || !g_enabled || Net()) return;
    __try {
        if (*reinterpret_cast<int*>(ebp + 0x7C) != 0) return;  // PLAYERMATCH=
        using LocFn = const wchar_t*(__cdecl*)(const wchar_t*, const wchar_t*, const char*, int, int);
        const wchar_t* label = reinterpret_cast<LocFn>(FN_Localize)(L"CONNECTIONTYPE", L"SplitScreen", "Localization\\Menus", 0, 0);
        FStr s{};
        reinterpret_cast<void(__fastcall*)(void*, void*, const wchar_t*)>(FN_StrCtorW)(&s, nullptr, label ? label : L"SPLIT SCREEN");
        reinterpret_cast<int(__fastcall*)(void*, void*, void*)>(FN_StrArrayAdd)(ebp + 0x44, nullptr, &s);
        reinterpret_cast<ThisVoidFn>(FN_StrEmpty)(&s, nullptr);
        const DWORD id = 2, avail = 1;
        reinterpret_cast<void(__fastcall*)(void*, void*, const DWORD*)>(FN_ArrayAdd)(ebp + 0x04, nullptr, &id);
        reinterpret_cast<void(__fastcall*)(void*, void*, const DWORD*)>(FN_ArrayAdd)(ebp + 0x34, nullptr, &avail);
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("Connection type SplitScreen (id 2) added");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Adding the SplitScreen connection type faulted (%08lX)", GetExceptionCode());
    }
}

__declspec(naked) static void Stub_ConnTypes() {
    __asm {
        pushad
        push ebp
        call AddSplitType
        add esp, 4
        popad
        push dword ptr [s_connPush]
        jmp dword ptr [s_connBack]
    }
}

// Pad gate 0x8F0009 (ecx = viewport). The callers keep the pad slot / device in edx: only eax may change.
// Retail 1.04 copy; Stub_PadGateUbi below is the same with the Ubisoft Connect build's globals.
__declspec(naked) static void Stub_PadGate() {
    __asm {
        cmp byte ptr [s_gate], 0
        je orig
        movzx eax, byte ptr [s_focus]
        ret
    orig:
        xor eax, eax
        cmp dword ptr [ecx + 0x414], eax
        je done
        cmp dword ptr ds:[0x01430E4C], eax
        je done
        cmp dword ptr [ecx + 0x388], eax
        jne one
        cmp dword ptr ds:[0x013A217C], eax
        je done
    one:
        xor eax, eax
        inc eax
    done:
        ret
    }
}

// Ubisoft Connect 2015 gate 0x8F0610: pad count 0x1431F14, 0x13A323C.
__declspec(naked) static void Stub_PadGateUbi() {
    __asm {
        cmp byte ptr [s_gate], 0
        je orig
        movzx eax, byte ptr [s_focus]
        ret
    orig:
        xor eax, eax
        cmp dword ptr [ecx + 0x414], eax
        je done
        cmp dword ptr ds:[0x01431F14], eax
        je done
        cmp dword ptr [ecx + 0x388], eax
        jne one
        cmp dword ptr ds:[0x013A323C], eax
        je done
    one:
        xor eax, eax
        inc eax
    done:
        ret
    }
}

namespace {

// ---------------------------------------------------------------------------------------------
// XInput (IAT)
// ---------------------------------------------------------------------------------------------
struct XPad {
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
struct XState {
    DWORD packet;
    XPad pad;
};
using XGetFn = DWORD(WINAPI*)(DWORD, XState*);
using XSetFn = DWORD(WINAPI*)(DWORD, void*);
XGetFn g_realGet = nullptr;
XSetFn g_realSet = nullptr;
HWND g_postWnd = nullptr;

void PostEsc() {
    if (!g_postWnd) return;
    PostMessageA(g_postWnd, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
    PostMessageA(g_postWnd, WM_KEYUP, VK_ESCAPE, 0xC0010001);
    Log("Player 2 START: pause");
}

DWORD WINAPI Hook_XGetState(DWORD idx, XState* s) {
    if (!s_gate || idx > 1) return g_realGet(idx, s);
    int phys = g_cfg.pad[idx];
    if (phys < 0) {
        if (s) memset(s, 0, sizeof(*s));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    DWORD r = g_realGet(static_cast<DWORD>(phys), s);
    if (idx == 1 && g_inGame && g_cfg.p2Pause && s) {
        bool start = r == ERROR_SUCCESS && (s->pad.buttons & XB_Start);
        if (start && !g_p2StartPrev) PostEsc();
        g_p2StartPrev = start;
        s->pad.buttons &= static_cast<WORD>(~XB_Start);
    }
    return r;
}

DWORD WINAPI Hook_XSetState(DWORD idx, void* v) {
    int role = g_rumbleRole;
    if (role < 0) return g_realSet(idx, v);
    int phys = g_cfg.pad[role];
    return phys < 0 ? ERROR_SUCCESS : g_realSet(static_cast<DWORD>(phys), v);
}

// ---------------------------------------------------------------------------------------------
// Viewport input hooks
// ---------------------------------------------------------------------------------------------
constexpr int kPass = -1, kIdle = -2;

// The player an input belongs to: 0 / 1, kIdle (the lobby's second input during a match) or kPass.
int RoleOf(BYTE* e, BYTE* vp, BYTE* in, bool* game) {
    BYTE* v1 = Vp1(e);
    BYTE* v2 = Vp2(e);
    *game = SplitFlag(e) && v2;
    if (vp == v2 && v2) return 1;
    if (vp != v1) return kPass;
    if (in && in == PTR(v1, VP_Input2)) return *game ? kIdle : 1;
    return 0;
}

using ReadFn = void(__fastcall*)(void*, void*, int, void*, double);
ReadFn g_origRead = nullptr;
bool g_wasActive = false;

void __fastcall Hook_ReadInput(BYTE* vp, void* edx, int a, BYTE* in, double t) {
    BYTE* e = nullptr;
    int role = kPass;
    bool game = false;
    __try {
        e = Engine();
        if (g_endPending && e) EndSession(e, "map");
        bool act = Active(e);
        if (!act && g_wasActive && e) {
            RestoreTables();
            if (BYTE* v1 = Vp1(e)) SetId(PTR(v1, VP_Input), -1);
            g_inGame = false;
        }
        g_wasActive = act;
        if (act) {
            role = RoleOf(e, vp, in, &game);
            if (role != kPass) {
                if (game != g_inGame) {
                    g_inGame = game;
                    Log(game ? "Split match: both viewports active" : "Split lobby");
                }
                if (role == kIdle) return;
                BYTE* v1 = Vp1(e);
                g_postWnd = GameWindow(v1);
                if (game && role == 0) EnsureLayout(e, v1, Vp2(e));
                SetId(in, role);
                PrepTables(role);
                s_focus = GameIsForeground() ? 1 : 0;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        role = kPass;
    }
    if (role < 0) return g_origRead(vp, edx, a, in, t);
    s_gate = 1;
    g_origRead(vp, edx, a, in, t);
    s_gate = 0;
}

using RumbleFn = void(__fastcall*)(void*, void*, float, float, int);
RumbleFn g_origRumble = nullptr;

void __fastcall Hook_Rumble(BYTE* vp, void* edx, float l, float r, int force) {
    int role = -1;
    __try {
        BYTE* e = Engine();
        if (Active(e)) {
            bool game;
            role = RoleOf(e, vp, nullptr, &game);
            if (role < 0) role = -1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        role = -1;
    }
    g_rumbleRole = role;
    g_origRumble(vp, edx, l, r, force);
    g_rumbleRole = -1;
}

using AssignFn = int(__fastcall*)(void*, void*, BYTE*);
AssignFn g_origAssign = nullptr;

// Only reached for an input with id -1: the game would give it the main pad.
int __fastcall Hook_AssignPad(BYTE* vp, void* edx, BYTE* in) {
    __try {
        BYTE* e = Engine();
        if (Active(e)) {
            bool game;
            int role = RoleOf(e, vp, in, &game);
            if (role == kIdle) return -1;
            if (role >= 0) {
                SetId(in, role);
                return role;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return g_origAssign(vp, edx, in);
}

using DIPollFn = int(__fastcall*)(void*, void*, void*, int);
DIPollFn g_origDIPoll = nullptr;

// DirectInput poll of an XInput pad: split players read XInput only, and slot 1 may have no device.
int __fastcall Hook_DIPoll(void* vp, void* edx, void* state, int id) {
    if (s_gate) return 1;
    return g_origDIPoll(vp, edx, state, id);
}

// ---------------------------------------------------------------------------------------------
// FOV multiplier
// ---------------------------------------------------------------------------------------------
using FovFn = float(__fastcall*)(void*, void*);
FovFn g_nextFov1 = nullptr, g_nextFov2 = nullptr;

float SplitFov(FovFn next, BYTE* cam, void* edx) {
    float v = next(cam, edx);
    __try {
        BYTE* e = Engine();
        if (!g_installed || !e || !SplitFlag(e) || U32(cam, CAM_NoSplitFov)) return v;
        if (g_cfg.fov > 0.f) return g_cfg.fov;
        if (g_cfg.horizontal) return 1.0f;  // a top / bottom half is already wider than the full screen
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return v;
}
float __fastcall Hook_SplitFov1(BYTE* cam, void* edx) { return SplitFov(g_nextFov1, cam, edx); }
float __fastcall Hook_SplitFov2(BYTE* cam, void* edx) { return SplitFov(g_nextFov2, cam, edx); }

// ---------------------------------------------------------------------------------------------
// Top / bottom HUD: the full-screen co-op movie, moved into each player's half every frame
// ---------------------------------------------------------------------------------------------
struct GVal {
    DWORD type;  // 3 = number; 0x13 asks GetVariable to convert to a number
    DWORD pad;
    double num;
};
using GetVarFn = bool(__fastcall*)(void*, void*, GVal*, const char*);
using SetVarFn = bool(__fastcall*)(void*, void*, const char*, const GVal*, int);

// GViewport: BufferWidth, BufferHeight, Left, Top, Width, Height, ...
struct GViewport {
    int bw, bh, left, top, width, height;
};

enum : signed char { kL = -1, kC = 0, kR = 1, kSide = 2, kFill = 3 };  // kSide: player 1 left, player 2 right
struct HudClip {
    const char* name;
    signed char ax;
};
const HudClip kHud[] = {
    {"SuppressionHalo", kFill}, {"HealthFeedback", kFill}, {"BlackFlash", kFill},
    {"Turret", kC}, {"HudReticule", kC}, {"HudSubtitle", kC}, {"HudTimer", kC}, {"GodModeFeedback", kC},
    {"InstructionMessage2", kC}, {"PECMain", kC}, {"LastStandMod", kC}, {"HunterMod", kC},
    {"PiP_Bar", kL}, {"InstructionMessage", kL}, {"CameraInformation", kL},
    {"CoopObjectives", kR}, {"Challenge", kR}, {"HUD_GameMessage", kR}, {"EMPHealthObjectives", kR},
    {"Hacking", kR}, {"HUDBar", kR}, {"FaceOffMod", kR}, {"CosteReload", kR},
    {"HudAButton", kSide}, {"HudBButton", kSide}, {"HudXButton", kSide}, {"HudYButton", kSide},
    {"HudLBButton", kSide}, {"HudRBButton", kSide}, {"HudLTButton", kSide}, {"HudRTButton", kSide},
    {"HudStartButton", kSide}, {"HudSelectButton", kSide}, {"HudDPadUpButton", kSide},
    {"HudDPadDownButton", kSide}, {"HudDPadLeftButton", kSide}, {"HudDPadRightButton", kSide},
    {"HudDPadLeftRightButton", kSide}, {"HudXHoldButton", kSide}, {"HudPressLTHButton", kSide},
    {"HudPressRTHButton", kSide},
};
constexpr int kNumHud = sizeof(kHud) / sizeof(kHud[0]);
const char* const kProps[4] = {"_x", "_y", "_xscale", "_yscale"};

struct PropSt {
    double orig, wrote;
    bool have;
};
struct HudMovie {
    BYTE* movie;
    DWORD seen;  // tick of the last frame it was drawn
    bool active;
    BYTE skip[kNumHud];  // frames to wait before looking for a missing clip again
    PropSt p[kNumHud][4];
};
HudMovie g_hm[4];

HudMovie* HudState(BYTE* movie, bool make) {
    DWORD now = GetTickCount();
    for (HudMovie& m : g_hm)
        if (m.movie == movie) {
            m.seen = now;
            return &m;
        }
    if (!make) return nullptr;
    HudMovie* slot = &g_hm[0];  // a free one, else the one not drawn for longest (an earlier map's)
    for (HudMovie& m : g_hm) {
        if (!m.movie || !m.active) {
            slot = &m;
            break;
        }
        if (now - m.seen > now - slot->seen) slot = &m;
    }
    memset(slot, 0, sizeof(*slot));
    slot->movie = movie;
    slot->seen = now;
    return slot;
}

// The game (or the movie) set a new value: take it as the new original.
bool Track(void* view, const char* path, PropSt& st) {
    GVal v{0x13, 0, 0.0};
    if (!reinterpret_cast<GetVarFn>(VF(view, GFX_GetVar))(view, nullptr, &v, path) || (v.type & 0x0F) != 3) {
        st.have = false;
        return false;
    }
    if (!st.have || fabs(v.num - st.wrote) > 0.01) {
        st.orig = st.wrote = v.num;
        st.have = true;
    }
    return true;
}

void Put(void* view, const char* path, PropSt& st, double val) {
    if (fabs(val - st.wrote) < 0.001) return;
    GVal v{3, 0, val};
    reinterpret_cast<SetVarFn>(VF(view, GFX_SetVar))(view, nullptr, path, &v, 1);
    st.wrote = val;
}

void RestoreHud(void* view, HudMovie& hm) {
    char path[64];
    for (int c = 0; c < kNumHud; ++c)
        for (int p = 0; p < 4; ++p)
            if (hm.p[c][p].have) {
                snprintf(path, sizeof(path), "_root.%s.%s", kHud[c].name, kProps[p]);
                if (Track(view, path, hm.p[c][p])) Put(view, path, hm.p[c][p], hm.p[c][p].orig);
            }
    hm.active = false;
}

// The split HUD object a co-op HUD movie belongs to, or null.
BYTE* SplitHudOf(BYTE* movie) {
    const char* path = reinterpret_cast<const char*>(U32(movie, MV_Path));
    if (!path) return nullptr;
    char low[96];
    size_t i = 0;
    for (; path[i] && i < sizeof(low) - 1; ++i) low[i] = static_cast<char>(tolower(static_cast<unsigned char>(path[i])));
    low[i] = 0;
    if (!strstr(low, "hud_multi.")) return nullptr;
    if (static_cast<int>(U32(movie, MV_Owners + 4)) <= 0) return nullptr;
    BYTE* hud = PTR(PTR(movie, MV_Owners), 0);
    return hud && U32(hud, 0) == VT_MainHud && U32(hud, HUD_Split) ? hud : nullptr;
}

void MoveHud(BYTE* movie, BYTE* hud, const GViewport* gv) {
    void* view = PTR(movie, MV_View);
    BYTE* desc = PTR(movie, 0x20);
    BYTE* e = Engine();
    BYTE* pv = PTR(hud, HUD_Vp);
    if (!view || !desc || !e || !pv || gv->width <= 0 || gv->height <= 0) return;
    if (pv != Vp1(e) && pv != Vp2(e)) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("Split HUD %p: viewport %p is neither player's; not moved", hud, pv);
        }
        return;
    }
    double SW = static_cast<int>(U32(desc, 8)), SH = static_cast<int>(U32(desc, 0xC));
    if (SW <= 0 || SH <= 0) return;
    // The player's viewport in stage units (the movie spans the whole client).
    double aL = (static_cast<int>(U32(pv, VP_OrgX)) - gv->left) * SW / gv->width;
    double aT = (static_cast<int>(U32(pv, VP_OrgY)) - gv->top) * SH / gv->height;
    double aW = static_cast<int>(U32(pv, VP_SizeX)) * SW / gv->width;
    double aH = static_cast<int>(U32(pv, VP_SizeY)) * SH / gv->height;
    if (aW <= 1 || aH <= 1) return;
    HudMovie* hm = HudState(movie, true);
    if (!hm) return;
    double kx = aW / SW, ky = aH / SH, k = kx < ky ? kx : ky;
    double cx = aL + aW / 2, cy = aT + aH / 2;
    bool p2 = U32(hud, HUD_IsP2) != 0;
    if (!hm->active) Log("Player %d HUD %p moved to stage %.0f,%.0f %.0fx%.0f (scale %.2f)", p2 ? 2 : 1, movie, aL, aT, aW, aH, k);
    char path[64];
    for (int c = 0; c < kNumHud; ++c) {
        if (hm->skip[c]) {
            --hm->skip[c];
            continue;
        }
        signed char ax = kHud[c].ax == kSide ? (p2 ? kR : kL) : kHud[c].ax;
        for (int p = 0; p < 4; ++p) {
            snprintf(path, sizeof(path), "_root.%s.%s", kHud[c].name, kProps[p]);
            PropSt& st = hm->p[c][p];
            if (!Track(view, path, st)) {
                if (p == 0) {
                    hm->skip[c] = 120;  // no such clip (yet)
                    break;
                }
                continue;
            }
            double o = st.orig, v;
            if (ax == kFill)
                v = p == 0 ? cx + (o - SW / 2) * kx : p == 1 ? cy + (o - SH / 2) * ky : p == 2 ? o * kx : o * ky;
            else if (p == 0)
                v = ax == kL ? aL + o * k : ax == kR ? aL + aW - (SW - o) * k : cx + (o - SW / 2) * k;
            else
                v = p == 1 ? cy + (o - SH / 2) * k : o * k;
            Put(view, path, st, v);
        }
    }
    hm->active = true;
}

BYTE* g_vpMovie = nullptr;  // edi at the GViewport call (render loop)

void __cdecl AfterViewport(GViewport* gv) {
    BYTE* movie = g_vpMovie;
    if (!g_installed || !g_flashOk || !movie) return;
    __try {
        BYTE* hud = Net() ? nullptr : SplitHudOf(movie);
        HudMovie* hm = HudState(movie, false);
        if (!hud && !(hm && hm->active)) return;
        BYTE* e = Engine();
        BYTE* m = e ? PTR(e, E_FlashMgr) : nullptr;
        if (m) reinterpret_cast<int(__fastcall*)(void*, void*, int)>(FN_FlashLock)(m, nullptr, 1);
        if (hud) MoveHud(movie, hud, gv);
        else if (void* view = PTR(movie, MV_View)) RestoreHud(view, *hm);
        if (m) reinterpret_cast<ThisVoidFn>(FN_FlashUnlock)(m, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("HUD move faulted (%08lX)", GetExceptionCode());
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Prompt glyphs: the game reads player 1's "use controller" for every HUD. Around the HUD element
// calls below it is set for the element's player (player 2: pad; player 1: pad if Player1 is one).
// ---------------------------------------------------------------------------------------------
struct GlyphSite {
    DWORD slot, fn;
    void* next;
};
// Retail 1.04 slots. Ubisoft Connect 2015: every slot +0x228 (same classes: FlashHudCoste, MarkerManager,
// Inventory, PEC, Revive, Objectives, Buttons), updates 0xD96D3A / 0xD97B27 / 0xD99D43 / 0xDA3CF6, SetText
// 0xDAAE48 / 0xDAAE81.
GlyphSite g_glyph[] = {
    {VA(0x011B25B4, 0x011B27DC), VA(0x00D96E99, 0x00D96D3A)}, {VA(0x011B27FC, 0x011B2A24), VA(0x00D97C86, 0x00D97B27)},
    {VA(0x011B32D4, 0x011B34FC), VA(0x00D99EA2, 0x00D99D43)}, {VA(0x011B4E58, 0x011B5080), VA(0x00DA3D88, 0x00DA3CF6)},
    {VA(0x011B25B8, 0x011B27E0), VA(0x00DAAED2, 0x00DAAE48)}, {VA(0x011B2800, 0x011B2A28), VA(0x00DAAED2, 0x00DAAE48)},
    {VA(0x011B32D8, 0x011B3500), VA(0x00DAAED2, 0x00DAAE48)}, {VA(0x011B3470, 0x011B3698), VA(0x00DAAED2, 0x00DAAE48)},
    {VA(0x011B4178, 0x011B43A0), VA(0x00DAAED2, 0x00DAAE48)}, {VA(0x011B4498, 0x011B46C0), VA(0x00DAAED2, 0x00DAAE48)},
    {VA(0x011B25BC, 0x011B27E4), VA(0x00DAAF0B, 0x00DAAE81)}, {VA(0x011B2804, 0x011B2A2C), VA(0x00DAAF0B, 0x00DAAE81)},
    {VA(0x011B32DC, 0x011B3504), VA(0x00DAAF0B, 0x00DAAE81)}, {VA(0x011B3474, 0x011B369C), VA(0x00DAAF0B, 0x00DAAE81)},
    {VA(0x011B417C, 0x011B43A4), VA(0x00DAAF0B, 0x00DAAE81)}, {VA(0x011B449C, 0x011B46C4), VA(0x00DAAF0B, 0x00DAAE81)},
};
constexpr int kNumGlyph = sizeof(g_glyph) / sizeof(g_glyph[0]);

struct GlyphFrame {
    DWORD ret;
    DWORD* field;
    DWORD old;
};
GlyphFrame g_gf[16];
int g_gd = 0;

// Returns next in the low half; the high half is 1 when the setting was changed (call through, then leave).
unsigned __int64 __cdecl GlyphEnter(BYTE* self, DWORD index, DWORD ret) {
    DWORD next = reinterpret_cast<DWORD>(g_glyph[index].next);
    DWORD* f = nullptr;
    DWORD want = 0;
    if (g_gd < 16 && g_installed && g_inGame) {
        __try {
            BYTE* hud = PTR(self, EL_Hud);
            if (hud && U32(hud, HUD_Split) && !Net()) {
                want = U32(hud, HUD_IsP2) || g_cfg.pad[0] >= 0 ? 1u : 0u;
                BYTE* e = Engine();
                BYTE* pm = e ? ProfileMgr(e) : nullptr;
                BYTE* s = pm ? reinterpret_cast<ThisPtrFn>(FN_ProfileSettings)(pm, nullptr) : nullptr;
                if (s && (U32(s, PS_UseController) != 0) != (want != 0)) f = reinterpret_cast<DWORD*>(s + PS_UseController);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            f = nullptr;
        }
    }
    if (!f) return next;
    g_gf[g_gd++] = {ret, f, *f};
    *f = want;
    return (1ull << 32) | next;
}

DWORD __cdecl GlyphLeave() {
    GlyphFrame& g = g_gf[--g_gd];
    *g.field = g.old;
    return g.ret;
}

}  // namespace

static void* s_nextVpLoop = reinterpret_cast<void*>(FN_GViewport);
static void* s_nextVpOne = reinterpret_cast<void*>(FN_GViewport);
static void* s_afterViewport = reinterpret_cast<void*>(&AfterViewport);
static void* s_glyphEnter = reinterpret_cast<void*>(&GlyphEnter);
static void* s_glyphLeave = reinterpret_cast<void*>(&GlyphLeave);
static DWORD s_promptBack = BACK_PromptWidths;

// GViewport ctor call (thiscall, 7 args, edi = movie): the next hook (or the ctor) runs with edi intact.
#define VIEWPORT_STUB(name, next)                                         \
    __declspec(naked) static void name() {                                \
        __asm { push ecx }                                                \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { push dword ptr [esp + 0x20] }                             \
        __asm { call dword ptr [next] }                                   \
        __asm { mov g_vpMovie, edi }                                      \
        __asm { call dword ptr [s_afterViewport] }                        \
        __asm { pop eax }                                                 \
        __asm { ret 0x1C }                                                \
    }
VIEWPORT_STUB(Stub_VpLoop, s_nextVpLoop)
VIEWPORT_STUB(Stub_VpOne, s_nextVpOne)
#undef VIEWPORT_STUB

// Prompt HUD rebuild (0xDA3E2D): the width arrays are appended to without being cleared.
__declspec(naked) static void Stub_PromptWidths() {
    __asm {
        mov dword ptr [ebx + 0x68], 0
        mov dword ptr [ebx + 0x78], 0
        xor esi, esi
        cmp dword ptr [ebx + 0x10], edi
        jmp dword ptr [s_promptBack]
    }
}

// Reached from a per-slot thunk "push index; jmp" with the caller's return address above the index.
// Any argument count: the return address is kept aside while the original runs.
__declspec(naked) static void Stub_Glyph() {
    __asm {
        push ecx
        push edx
        push dword ptr [esp + 0xC]
        push dword ptr [esp + 0xC]
        push ecx
        call dword ptr [s_glyphEnter]
        add esp, 0xC
        mov [esp + 8], eax
        test edx, edx
        pop edx
        pop ecx
        jnz wrapped
        ret
    wrapped:
        add esp, 8
        call eax
        push eax
        push edx
        call dword ptr [s_glyphLeave]
        mov ecx, eax
        pop edx
        pop eax
        jmp ecx
    }
}

namespace {

// ---------------------------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------------------------
bool ExeOk() {
    if (GetModuleHandleA(nullptr) != reinterpret_cast<HMODULE>(0x400000)) return false;
    return scc::GameBuild() != scc::BUILD_UNKNOWN;
}

// IAT slot of an import by ordinal.
bool IatIsOrdinal(DWORD slot, const char* dll, WORD ordinal) {
    BYTE* exe = reinterpret_cast<BYTE*>(0x400000);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(exe + reinterpret_cast<IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(exe + dir.VirtualAddress); d->Name; ++d) {
        if (_stricmp(reinterpret_cast<char*>(exe + d->Name), dll) != 0 || !d->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(exe + d->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(exe + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
            if (reinterpret_cast<DWORD>(&slots->u1.Function) == slot)
                return IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && IMAGE_ORDINAL(names->u1.Ordinal) == ordinal;
    }
    return false;
}

void* SwapIat(DWORD slot, void* fn) {
    void** p = reinterpret_cast<void**>(slot);
    DWORD old;
    if (!VirtualProtect(p, 4, PAGE_READWRITE, &old)) return nullptr;
    void* prev = *p;
    *p = fn;
    VirtualProtect(p, 4, old, &old);
    return prev;
}

bool IsCall(DWORD site) { return *reinterpret_cast<BYTE*>(site) == 0xE8; }

// A 5-byte call site another mod may share: *next gets the original or that mod's hook.
template <class H, class F>
bool Chain(DWORD site, DWORD orig, H hook, F* next) {
    int r = scc::ChainCall5(site, orig, reinterpret_cast<void*>(hook), reinterpret_cast<void**>(next));
    if (r <= 0) Log("Call site %08lX: %s", site, r == 0 ? "unexpected target" : "write failed");
    return r > 0;
}
bool ChainStub(DWORD site, DWORD orig, void (*stub)(), void** next) {
    int r = scc::ChainCall5(site, orig, reinterpret_cast<void*>(stub), next);
    if (r <= 0) Log("Call site %08lX: %s", site, r == 0 ? "unexpected target" : "write failed");
    return r > 0;
}

// A vtable slot another mod may share: the call goes through a "push index; jmp Stub_Glyph" thunk.
bool ChainGlyphSlots() {
    BYTE* code = static_cast<BYTE*>(VirtualAlloc(nullptr, kNumGlyph * 10, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!code) return false;
    for (int i = 0; i < kNumGlyph; ++i) {
        BYTE* t = code + i * 10;
        t[0] = 0x68;
        *reinterpret_cast<DWORD*>(t + 1) = static_cast<DWORD>(i);
        t[5] = 0xE9;
        *reinterpret_cast<DWORD*>(t + 6) = reinterpret_cast<DWORD>(&Stub_Glyph) - reinterpret_cast<DWORD>(t + 10);
    }
    DWORD old;
    VirtualProtect(code, kNumGlyph * 10, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, kNumGlyph * 10);
    scc::PatchLock lock;
    int n = 0;
    for (int i = 0; i < kNumGlyph; ++i) {
        GlyphSite& g = g_glyph[i];
        DWORD cur = U32(reinterpret_cast<void*>(g.slot), 0);
        HMODULE owner = nullptr;
        bool other = cur != g.fn && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                       reinterpret_cast<LPCSTR>(cur), &owner) &&
                     owner != GetModuleHandleA(nullptr);
        if (cur != g.fn && !other) continue;
        g.next = reinterpret_cast<void*>(cur);
        if (PatchSlot(g.slot, 0, code + i * 10)) ++n;
    }
    Log("Prompt glyph hooks: %d of %d HUD slots", n, kNumGlyph);
    return n > 0;
}

bool WriteJmp(DWORD at, const void* fn) {
    BYTE b[5] = {0xE9};
    *reinterpret_cast<DWORD*>(b + 1) = reinterpret_cast<DWORD>(fn) - (at + 5);
    return WriteCode(at, b, 5);
}

bool SlotIs(DWORD vt, DWORD slot, DWORD fn) { return U32(reinterpret_cast<void*>(vt), slot) == fn; }

// MSVC RTTI: vtable[-1] = complete object locator, +0xC its type descriptor, name at +8.
bool RttiIs(DWORD vt, const char* name) {
    __try {
        const BYTE* col = reinterpret_cast<const BYTE*>(*reinterpret_cast<const DWORD*>(vt - 4));
        const BYTE* td = PTR(col, 0xC);
        return strcmp(reinterpret_cast<const char*>(td + 8), name) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The front-end manager's own command handler (optional; see VT_Menu3DMgr). It must still call the base
// handler directly, so a command never runs through both hooks.
void InstallFrontEndCommand() {
    if (!VT_Menu3DMgr) {
        Log("Front-end menu manager (FlashMenu3DManager) not mapped on this build; base command hook only");
        return;
    }
    const DWORD call = FN_Command3D + OFF_Command3DBaseCall;
    bool ok = RttiIs(VT_Menu3DMgr, RTTI_Menu3DMgr) && SlotIs(VT_Menu3DMgr, SLOT_Command, FN_Command3D) &&
              CheckBytes(FN_Command3D, "55 8D 6C 24 94 81 EC A0 00 00 00 53 56 57 33 FF 47") &&
              CheckBytes(call - 11, "FF 75 7C 8B CB FF 75 78 FF 75 74 E8") && IsCall(call) &&
              call + 5 + *reinterpret_cast<const LONG*>(call + 1) == FN_Command;
    if (!ok) {
        Log("Warning: front-end menu manager (FlashMenu3DManager) command handler differs; SPLIT SCREEN from the "
            "main menu will not start a split session (no player 2 profile or lobby input)");
        return;
    }
    g_origCmd3D = reinterpret_cast<CmdFn>(FN_Command3D);
    if (PatchSlot(VT_Menu3DMgr, SLOT_Command, reinterpret_cast<void*>(&Hook_Command3D)))
        Log("Front-end menu command hook installed (FlashMenu3DManager 0x%lX +0x%lX)", VT_Menu3DMgr, SLOT_Command);
    else
        Log("Warning: front-end menu command hook could not be written; split sessions will not start from the main menu");
}

void Install() {
    struct Check {
        bool ok;
        const char* what;
    };
    const Check core[] = {
        {SlotIs(VT_PreGameMgr, SLOT_Command, FN_Command) && CheckBytes(FN_Command, "55 8D 6C 24 94 81 EC 20 02 00 00 53"),
         "pre-game command handler"},
        {SlotIs(VT_WinViewport, SLOT_ReadInput, FN_ReadInput) && CheckBytes(FN_ReadInput, "55 8D AC 24 30 FD FF FF 81 EC 50 03 00 00"),
         "ReadInput"},
        {SlotIs(VT_WinViewport, SLOT_Rumble, FN_Rumble) && CheckBytes(FN_Rumble, "55 8B EC 56 8B F1 33 D2 39 96 88 03 00 00"),
         "rumble"},
        {SlotIs(VT_WinViewport, SLOT_AssignPad, FN_AssignPad) &&
             CheckBytes(FN_AssignPad, Pick("8B 4C 24 04 8B 01 56 0F B6 35 1A 0E 43 01", "8B 4C 24 04 8B 01 56 0F B6 35 E2 1E 43 01")),
         "main pad assign"},
        {CheckBytes(FN_PadGate, Pick("33 C0 39 81 14 04 00 00 74 1B 39 05 4C 0E 43 01 74 13 39 81 88 03 00 00 75 08 39 05 7C 21 3A 01 74 03 33 C0 40 C3",
                                     "33 C0 39 81 14 04 00 00 74 1B 39 05 14 1F 43 01 74 13 39 81 88 03 00 00 75 08 39 05 3C 32 3A 01 74 03 33 C0 40 C3")),
         "pad gate"},
        {IsCall(CALL_DIPoll), "DirectInput poll call"},
        {IsCall(CALL_Layout) && CheckBytes(FN_Layout, "55 8B EC 83 EC 10 53 56 8B F1 8B 46 44 33 DB 3B C3 57 0F 84"),
         "layout call"},
        {IsCall(CALL_HasSplit) && CheckBytes(CALL_HasSplit - 7, Pick("68 A0 79 0B 01 8B CF", "68 F8 79 0B 01 8B CF")) &&
             CheckBytes(FN_IsEntryUrl, Pick("55 8B EC 83 EC 3C 56 8B F1 68 F8 FC 42 01", "55 8B EC 83 EC 3C 56 8B F1 68 B8 0D 43 01")),
         "LoadMap split option"},
        {CheckBytes(FN_SessionGetInt, "8B 41 28 85 C0 74 18 8B 40 5C 8B 4C 24 04"), "Session::GetInt"},
        {CheckBytes(FN_ConstructObject, "55 8B EC 56 8B 75 08 57") &&
             CheckBytes(FN_TransientPkg, Pick("A1 54 7F 40 01 C3", "A1 14 90 40 01 C3")) &&
             CheckBytes(SITE_InputCtor, Pick("89 43 54 FF 35 D8 5E 26 01", "89 43 54 FF 35 78 6F 26 01")),
         "UInput construction"},
        {CheckBytes(FN_GetProfile, "8B 54 24 04 33 C0 83 FA 03 77 07 8B 84 91 A8 00 00 00 C2 04 00") &&
             U32(reinterpret_cast<void*>(VT_ProfileMgr), VF_SignIn) == FN_SignIn,
         "profile manager"},
        {IatIsOrdinal(IAT_XGetState, "XINPUT1_3.dll", 2) && IatIsOrdinal(IAT_XSetState, "XINPUT1_3.dll", 3), "XInput imports"},
        {CheckBytes(SITE_GateCall1, "8B CE E8 88 F4 FF FF 85 C0") && CheckBytes(SITE_GateCall2, "8B CE E8 74 EF FF FF 85 C0 0F 84"),
         "pad gate callers"},
    };
    bool all = true;
    for (const Check& c : core)
        if (!c.ok) {
            Log("Unexpected code: %s; nothing installed", c.what);
            all = false;
        }
    if (!all) return;

    g_origCmd = reinterpret_cast<CmdFn>(FN_Command);
    g_origRead = reinterpret_cast<ReadFn>(FN_ReadInput);
    g_origRumble = reinterpret_cast<RumbleFn>(FN_Rumble);
    g_origAssign = reinterpret_cast<AssignFn>(FN_AssignPad);
    g_realGet = reinterpret_cast<XGetFn>(SwapIat(IAT_XGetState, reinterpret_cast<void*>(&Hook_XGetState)));
    g_realSet = reinterpret_cast<XSetFn>(SwapIat(IAT_XSetState, reinterpret_cast<void*>(&Hook_XSetState)));
    if (!g_realGet || !g_realSet) {
        Log("XInput IAT patch failed; nothing else installed");
        return;
    }
    bool ok = PatchSlot(VT_PreGameMgr, SLOT_Command, reinterpret_cast<void*>(&Hook_Command)) &&
              PatchSlot(VT_WinViewport, SLOT_ReadInput, reinterpret_cast<void*>(&Hook_ReadInput)) &&
              PatchSlot(VT_WinViewport, SLOT_Rumble, reinterpret_cast<void*>(&Hook_Rumble)) &&
              PatchSlot(VT_WinViewport, SLOT_AssignPad, reinterpret_cast<void*>(&Hook_AssignPad)) &&
              Chain(CALL_DIPoll, FN_DIPoll, &Hook_DIPoll, &g_origDIPoll) &&
              Chain(CALL_Layout, FN_Layout, &Hook_Layout, &g_origLayout) &&
              Chain(CALL_HasSplit, FN_HasOption, &Hook_HasSplit, &g_origHasOpt) &&
              WriteJmp(FN_PadGate, reinterpret_cast<void*>(kUbi ? &Stub_PadGateUbi : &Stub_PadGate));
    g_installed = ok;
    Log(ok ? "Core hooks installed (menu commands, input, rumble, pads, gate, layout, split URL)" : "A core patch failed");
    if (!ok) return;

    InstallFrontEndCommand();

    if (CheckBytes(SITE_ConnTypes, Pick("68 D4 DA 1A 01 8D 4D 1C E8", "68 FC DC 1A 01 8D 4D 1C E8")) && WriteJmp(SITE_ConnTypes, reinterpret_cast<void*>(&Stub_ConnTypes)))
        Log("Menu entry hook installed (GetConnectionTypes)");
    else
        Log("GetConnectionTypes differs; no SPLIT SCREEN menu entry");

    if (IsCall(CALL_Fov1) && IsCall(CALL_Fov2) && CheckBytes(FN_SplitFov, "55 8B EC 51 56 8B F1 E8")) {
        if (Chain(CALL_Fov1, FN_SplitFov, &Hook_SplitFov1, &g_nextFov1) &&
            Chain(CALL_Fov2, FN_SplitFov, &Hook_SplitFov2, &g_nextFov2))
            Log("FOV multiplier hook installed");
    } else {
        Log("Split FOV code differs; FOVMultiplier ignored");
    }
    if (!CheckBytes(SITE_MenuWidth, "D1 66 04")) Log("Menu width code differs; top/bottom menus keep double width");

    g_flashOk = CheckBytes(FN_FlashLock, "56 57 33 FF 8B F1 FF B6 2C 01 00 00") &&
                CheckBytes(FN_FlashUnlock, "FF B1 2C 01 00 00 FF 89 30 01 00 00") &&
                CheckBytes(FN_FlashRefit, "56 57 8B F1 33 FF 39 7E 50 7E");
    if (!g_flashOk) Log("Flash manager code differs; HUD size not refitted after a resize");

    if (g_flashOk && IsCall(CALL_VpLoop) && IsCall(CALL_VpOne) && CheckBytes(CALL_VpLoop - 3, "8D 4D C0 E8") &&
        CheckBytes(CALL_VpLoop + 5, "8B 4F 28 8B 01 8D 55 C0 52 FF 50 50") && CheckBytes(CALL_VpOne - 3, "8D 4D C4 E8") &&
        CheckBytes(CALL_VpOne + 5, "8B 4F 28 8B 01 6A 02 FF 50 58") &&
        ChainStub(CALL_VpLoop, FN_GViewport, &Stub_VpLoop, &s_nextVpLoop) &&
        ChainStub(CALL_VpOne, FN_GViewport, &Stub_VpOne, &s_nextVpOne)) {
        g_hudPathsOk = CheckBytes(SITE_HudPath1, Pick("68 88 ED 1A 01", "68 B0 EF 1A 01")) &&
                       CheckBytes(SITE_HudPath2, Pick("68 6C ED 1A 01", "68 94 EF 1A 01")) &&
                       strcmp(reinterpret_cast<const char*>(STR_HudMulti), "Ingame\\HUD_Multi.swf") == 0;
        if (g_hudPathsOk)
            Log("HUD viewport hooks installed (0x%lX, 0x%lX)", CALL_VpLoop, CALL_VpOne);
        else
            Log("HUD movie choice differs; top/bottom keeps the game's split HUDs");
        SetHudPaths();
    } else {
        Log("Flash viewport code differs; top/bottom keeps the game's split HUDs");
    }

    if (CheckBytes(SITE_PromptWidths, "33 F6 39 7B 10 0F 8E") && WriteJmp(SITE_PromptWidths, reinterpret_cast<void*>(&Stub_PromptWidths)))
        Log("Prompt width rebuild fix installed (0x%lX)", SITE_PromptWidths);
    else
        Log("Prompt HUD code differs; prompt widths left alone");

    if (!CheckBytes(FN_ProfileSettings, "FF B1 30 02 00 00 E8") || !ChainGlyphSlots())
        Log("Prompt glyph code differs; every HUD shows player 1's glyphs");
}

}  // namespace

// Re-reads the INI (Conviction.Sync, game thread). Layout, pads, profile name, pause and FOV apply live:
// a new layout at once in a split match, a new profile name at the next session. Enabled needs a restart.
extern "C" __declspec(dllexport) int __cdecl ConvictionReload() {
    bool wasHorizontal = g_cfg.horizontal;
    LoadCfg(true);
    if (g_cfg.horizontal != wasHorizontal) {
        g_relayout = true;
        if (g_installed) {
            SetMenuWidthPatch();
            SetHudPaths();
        }
    }
    return 1;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    GetModuleFileNameA(module, g_dir, MAX_PATH);
    if (char* slash = strrchr(g_dir, '\\')) *slash = '\0';
    snprintf(g_ini, sizeof(g_ini), "%s\\ConvictionSplitscreen.ini", g_dir);
    if (!scc::IsGameProcess()) return TRUE;
    scc::g_pid = GetCurrentProcessId();
    if (GetPrivateProfileIntA("Splitscreen", "Log", 1, g_ini) != 0) g_log = OpenLog(g_dir, "ConvictionSplitscreen");
    Log("ConvictionSplitscreen loaded");
    g_enabled = GetPrivateProfileIntA("Splitscreen", "Enabled", 1, g_ini) != 0;
    LoadCfg(true);
    if (!g_enabled) {
        Log("Enabled=0: nothing installed");
        return TRUE;
    }
    if (const char* other = scc::DoneByOther(scc::Job::Splitscreen)) {
        g_stepAside = true;
        Log("%s split screen is on: this mod steps aside", other);
        return TRUE;
    }
    Log("Game build: %s", scc::BuildName(scc::GameBuild()));
    if (!ExeOk()) {
        Log("Not available on this Conviction_game.exe build; nothing installed");
        return TRUE;
    }
    Install();
    return TRUE;
}
