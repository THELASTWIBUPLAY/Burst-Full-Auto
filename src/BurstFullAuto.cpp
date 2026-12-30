// BurstFullAuto.cpp - External ViceHook ASI plugin for GTA VI (Xbox Series 1.0.2.1)
// Converts burst-fire weapons (Hillinger Heathen, Deever Tech DSG, Girardi ES18)
// to Full-Auto with 2-mode Select-Fire (Full-Auto / 3-Round Burst)
// cleanly in runtime memory without modifying original .rpf game files.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "natives.h"

namespace {

// WeaponSpec (_0xBC92474A) hashes verified against GTA VI 1.0.2.1 metadata & vicerpf catalog
constexpr uint32_t kHashSpecHeathen = 0x1CDD313Eu;       // Hillinger Heathen (parent weapon_autorifle_bullpup)
constexpr uint32_t kHashSpecDsg     = 0x3B209582u;       // Deever Tech DSG (parent weapon_smg_tactical)
constexpr uint32_t kHashSpecEs18    = 0xB46F4EFEu;       // Girardi ES18 (parent weapon_pistol_military)
constexpr uint32_t kHashSpecEs9     = 0x362C337Eu;       // Girardi ES9 (never modified)

// WeaponControlGraphsTimings (_0x574EAA3E) hashes + ShotDelay key
constexpr uint32_t kTimingsHeathen  = 0x073E7A20u;       // 0.0667s (~900 RPM, unique to Heathen)
constexpr uint32_t kTimingsDsg      = 0x98F01100u;       // 0.0667s (~900 RPM, unique to DSG)
constexpr uint32_t kTimingsPistol   = 0xFB1CB0ECu;       // 0.1600s (~375 RPM, shared across pistols!)
constexpr uint32_t kTimingKeyShotDelay = 0x297A5E32u;

// Verified CWeaponInfo / WeaponSpec runtime layout offsets
constexpr size_t kOffsetDataPtr        = 0x10;           // Pointer to PSO struct (WeaponSpec 0x90B / CWeaponInfo 0x440B)
constexpr size_t kOffsetNameHash       = 0x20;           // uint32_t hash matched by item_def_by_hash
constexpr size_t kOffsetParentInfoPtr  = 0x28;           // CWeaponInfo* parent in WeaponSpec
constexpr size_t kOffsetDataBurstCount = 0x40;           // int32_t BurstCount (_0x89C3F85D) inside [obj+0x10]
constexpr size_t kOffsetDataBurstDelay = 0x44;           // float _0xD7D53058 inside [obj+0x10] (throttles CWeapon+0x11AC!)
constexpr size_t kOffsetFlagsByte0     = 0x74;           // WeaponFlags (_0x2772D9CA) byte 0 on WeaponSpec
constexpr size_t kOffsetFlagsByte4     = 0x78;           // WeaponFlags (_0x2772D9CA) byte 4 on WeaponSpec
constexpr size_t kOffsetFlagsByte5     = 0x79;           // WeaponFlags (_0x2772D9CA) byte 5 on WeaponSpec
constexpr size_t kOffsetParentDataFlagsByte0 = 0x348;    // WeaponFlags (_0x2772D9CA) byte 0 inside [CWeaponInfo+0x10]

constexpr uintptr_t kRvaWeaponFireBurst    = 0x010AA2F0u; // WeaponFireBurst_1410AA2F0 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaBuildShotEventFlags = 0x010AAC60u; // BuildShotEventFlags_1410AAC60 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaGetEffectiveBurst  = 0x001EA7B0u; // GetEffectiveBurst_1401EA7B0 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaResolveTimingEntry = 0x004EAF00u; // ResolveTimingEntry_1404EAF00 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaControlGraphCond   = 0x050AA210u; // Func_1450AA2F0 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaCWeaponPoolLookup  = 0x050AA6C0u; // CWeaponPool_Lookup_1450AA6C0 (Xbox 1.0.2.1)
constexpr uintptr_t kRvaCWeaponSetup       = 0x012E0F50u; // CWeaponSetup_1412E0F50 (Xbox 1.0.2.1)

constexpr uint8_t kFlagBitAutomatic    = 0x02u;          // flag 1   (byte 0 bit 1 -> Full-Auto)
constexpr uint8_t kFlagBitSemiAuto     = 0x04u;          // flag 0x22 (byte 4 bit 2 -> Semi-Auto / Single)
constexpr uint8_t kFlagBitAutoRumble   = 0x08u;          // flag 0x2B (byte 5 bit 3 -> Auto haptics)

constexpr const char* kSigGetWeaponInfo =
    "41 57 41 56 41 54 56 57 53 48 83 EC 28 85 C9 0F 84 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 D2";

constexpr const char* kSigTimingCallsite =
    "48 8B 48 58 BA 32 5E 7A 29 E8 ?? ?? ?? ?? 48 85 C0";

enum FireMode : int {
    MODE_FULL_AUTO = 0,
    MODE_BURST     = 1,
    kFireModeCount = 2
};

enum CycleStyle : int {
    CYCLE_3_MODES     = 0, // Full-Auto -> 3-Round Burst -> Single
    CYCLE_AUTO_BURST  = 1, // Full-Auto -> 3-Round Burst
    CYCLE_AUTO_SINGLE = 2, // Full-Auto -> Single
    kCycleStyleCount  = 3
};

enum NotifyStyle : int {
    NOTIFY_TOAST            = 0,
    NOTIFY_GAME_HUD         = 1,
    NOTIFY_BANNER           = 2,
    NOTIFY_BANNER_AND_TOAST = 3,
    kNotifyStyleCount       = 4
};

enum WeaponIndex : int {
    WEP_HEATHEN  = 0,
    WEP_DSG      = 1,
    WEP_ES18     = 2,
    kWeaponCount = 3
};

struct RpmPreset {
    const char* name;
    int rpmLabel;
    float delaySec; // <= 0 uses stock timing
};

constexpr RpmPreset kWeaponRpmPresets[] = {
    { "Stock ROF", 900,  -1.0f   },
    { "600 RPM",   600,  0.1000f },
    { "750 RPM",   750,  0.0800f },
    { "900 RPM",   900,  0.0667f },
    { "1000 RPM",  1000, 0.0600f },
    { "1200 RPM",  1200, 0.0500f },
};
constexpr int kWeaponRpmPresetCount = static_cast<int>(sizeof(kWeaponRpmPresets) / sizeof(kWeaponRpmPresets[0]));

constexpr RpmPreset kEs18RpmPresets[] = {
    { "Stock ROF", 1200, -1.0f   },
    { "375 RPM",   375,  0.1600f },
    { "450 RPM",   450,  0.1333f },
    { "600 RPM",   600,  0.1000f },
    { "750 RPM",   750,  0.0800f },
    { "900 RPM",   900,  0.0667f },
    { "1000 RPM",  1000, 0.0600f },
    { "1200 RPM",  1200, 0.0500f },
};
constexpr int kEs18RpmPresetCount = static_cast<int>(sizeof(kEs18RpmPresets) / sizeof(kEs18RpmPresets[0]));

constexpr const char* kStandardRpmOptions =
    "Stock ROF\n600 RPM\n750 RPM\n900 RPM\n1000 RPM\n1200 RPM";
constexpr const char* kEs18RpmOptions =
    "Stock ROF\n375 RPM\n450 RPM\n600 RPM\n750 RPM\n900 RPM\n1000 RPM\n1200 RPM";

struct WeaponConfig {
    uint32_t specHash;
    uint32_t timingsHash;
    bool timingsShared;
    bool parentIsUnique;
    bool vanillaAuto;
    uint32_t defaultBurstCount;
    int defaultStockRpm;
    const char* name;
    const char* shortName;
    const char* categoryTag;
    const char* iniModeKey;
    const char* iniRpmPresetKey;
    const char* iniDelayKey;
    const char* rpmMenuLabel;
    const char* rpmMenuOptions;
    const RpmPreset* rpmPresets;
    int rpmPresetCount;
};

constexpr WeaponConfig kWeaponConfigs[kWeaponCount] = {
    {
        kHashSpecHeathen,
        kTimingsHeathen,
        false,
        true,
        true,
        3u,
        900,
        "Hillinger Heathen",
        "Heathen AR",
        "Assault Rifle",
        "HeathenMode",
        "HeathenRpmPreset",
        "HeathenCustomShotDelaySec",
        "Heathen Full-Auto ROF",
        kStandardRpmOptions,
        kWeaponRpmPresets,
        kWeaponRpmPresetCount
    },
    {
        kHashSpecDsg,
        kTimingsDsg,
        false,
        true,
        true,
        3u,
        900,
        "Deever Tech DSG",
        "DSG SMG",
        "Submachine Gun",
        "DsgMode",
        "DsgRpmPreset",
        "DsgCustomShotDelaySec",
        "DSG Full-Auto ROF",
        kStandardRpmOptions,
        kWeaponRpmPresets,
        kWeaponRpmPresetCount
    },
    {
        kHashSpecEs18,
        kTimingsPistol,
        true,
        false,
        false,
        3u,
        1200,
        "Girardi ES18",
        "Girardi ES18",
        "Machine Pistol",
        "Es18Mode",
        "Es18RpmPreset",
        "Es18CustomShotDelaySec",
        "ES18 Full-Auto ROF",
        kEs18RpmOptions,
        kEs18RpmPresets,
        kEs18RpmPresetCount
    }
};

// Controller bitmasks in VhPad (normalized by ViceHook across Xbox XInput & PS DualSense/DS4)
constexpr WORD kPadBtnLeftThumb  = 0x0040u;  // LS / PS L3
constexpr WORD kPadBtnRightThumb = 0x0080u;  // RS / PS R3
constexpr uint32_t kL3ChordWaitMs    = 120u; // Wait briefly so L3+R3 Dead Eye does not switch firing mode
constexpr uint32_t kR3CooldownMs     = 200u; // Guard after R3 press/release (Zoom/Scope or Dead Eye)
constexpr uint32_t kToggleDebounceMs = 220u;
constexpr uint32_t kBannerDurationMs = 2200u;

struct PcKeyPreset {
    const char* name;
    int vk;
};

constexpr PcKeyPreset kPcKeyPresets[] = {
    { "B",            'B' },
    { "V",            'V' },
    { "C",            'C' },
    { "Mouse4 (X1)",  VK_XBUTTON1 },
    { "Mouse5 (X2)",  VK_XBUTTON2 },
    { "Middle Mouse", VK_MBUTTON },
    { "Left Ctrl",    VK_LCONTROL },
    { "Off",          0 },
};
constexpr int kPcKeyPresetCount = static_cast<int>(sizeof(kPcKeyPresets) / sizeof(kPcKeyPresets[0]));

constexpr uint32_t kBlockedGameStates =
    VH_STATE_LOADING | VH_STATE_FADED_OUT | VH_STATE_FADING | VH_STATE_MAP |
    VH_STATE_PAUSE_MENU | VH_STATE_PAUSED | VH_STATE_SWITCHING |
    VH_STATE_CUTSCENE | VH_STATE_DEAD | VH_STATE_SHOP_MENU |
    VH_STATE_PHONE | VH_STATE_MENU | VH_STATE_NOT_READY;

using FnKeyIsDown        = BOOL (*)(int vk);
using FnGameState        = uint32_t (*)(uint32_t* known);
using FnHudNotice        = int (*)(int kind, const char* text, float seconds);
using FnHudNoticeClear   = void (*)(int kind, int id);
using FnPedAmmo          = int (*)(Ped ped, VhAmmo* out, int cap);
using FnInputClaim       = int (*)(HMODULE module, const char* owner, const int* keys, int count, const char* label);
using FnInputRelease     = void (*)(int id);

using FnGetWeaponInfo          = void* (__fastcall*)(uint32_t weaponHash);
using FnGetControlGraphTimings = void* (__fastcall*)(uint32_t timingsHash);
using FnTimingMapLookup        = void* (__fastcall*)(void* timingsObj, uint32_t keyHash);

struct StructBlockState {
    void* objPtr = nullptr;
    uintptr_t burstAddr = 0;
    uintptr_t burstDelayAddr = 0;
    uintptr_t flagsBaseAddr = 0;
    uint32_t hash20 = 0;
    uint32_t origBurst = 0;
    float origBurstDelay = 0.0f;
    uint8_t origB0 = 0;
    uint8_t origB4 = 0;
    uint8_t origB5 = 0;
    bool valid = false;
};

struct TimingState {
    void* delayAddr = nullptr;
    float origDelaySec = 0.0f;
    bool valid = false;
};

struct WeaponRuntimeState {
    int mode = MODE_FULL_AUTO;
    int rpmPreset = 0;
    float customDelaySec = 0.0f;
    bool resolved = false;
    bool loggedLookup = false;
    bool loggedNull = false;
    int nullTicks = 0;
    StructBlockState spec{};
    StructBlockState parent{}; // Only used when cfg.parentIsUnique == true
    uint32_t effectiveOrigBurst = 3u;
    TimingState timing{};
    int menuItem = -1;
    int rpmMenuItem = -1;
};

HMODULE g_module = nullptr;
wchar_t g_iniPath[MAX_PATH] = {};

// Config state
int g_cycleStyle = CYCLE_3_MODES;
bool g_notify = true;
int g_notifyStyle = NOTIFY_TOAST;
bool g_aimToggleEnabled = true;
bool g_requireTargetHeld = true;
bool g_pcRequireAim = true;
int g_pcKeyPreset = 0;            // Default: 'B'
int g_pcCustomVk = 0;

WeaponRuntimeState g_weapons[kWeaponCount]{};
bool g_notifiedActive = false;

// ViceMenu handles
int g_menuPage = 0;
int g_itemCycleStyle = -1;
int g_itemAimToggle = -1;
int g_itemPcKey = -1;
int g_itemPcRequireAim = -1;
int g_itemNotifyStyle = -1;
int g_itemRequireTarget = -1;

// Optional ViceHook APIs (runtime resolved for 0.12+ .. 0.34+ compatibility)
bool g_vhApisResolved = false;
FnKeyIsDown g_fnKeyIsDown = nullptr;
FnGameState g_fnGameState = nullptr;
FnHudNotice g_fnHudNotice = nullptr;
FnHudNoticeClear g_fnHudNoticeClear = nullptr;
FnPedAmmo g_fnPedAmmo = nullptr;
FnInputClaim g_fnInputClaim = nullptr;
FnInputRelease g_fnInputRelease = nullptr;

// Input tracking
std::atomic<int> g_watchedPcVk{ 'B' };
std::atomic<bool> g_pcKeyHandlerEdge{ false };
int g_inputClaimId = 0;
bool g_prevL3Down = false;
bool g_prevR3Down = false;
bool g_prevPcKeyDown = false;
bool g_l3Pending = false;
bool g_l3TriggerConsumed = false;
ULONGLONG g_l3StartMs = 0;
ULONGLONG g_r3CooldownUntilMs = 0;
ULONGLONG g_lastToggleMs = 0;

// HUD overlay / banner tracking
int g_lastHudNoticeId = 0;
ULONGLONG g_bannerUntilMs = 0;
int g_bannerMode = MODE_FULL_AUTO;
char g_bannerText[128] = {};
char g_bannerHint[64] = {};

// Engine helpers
FnGetWeaponInfo g_fnGetWeaponInfo = nullptr;
FnGetControlGraphTimings g_fnGetTimings = nullptr;
FnTimingMapLookup g_fnTimingMapLookup = nullptr;
bool g_patternsFailedLogged = false;

using FnWeaponFireBurst = void (__fastcall*)(void* weapon, void* fireCtx);
using FnGetEffectiveBurst = uint32_t (__fastcall*)(uint32_t specBurst, void* parentInfo);
using FnResolveTimingEntry = void* (__fastcall*)(void* cg, void* node, void* timingValue);
using FnControlGraphCond = uint8_t (__fastcall*)(void* ctx, void* fromNode, void* toNode);
using FnCWeaponPoolLookup = void* (__fastcall*)(uint32_t handle);
using FnCWeaponSetup = void (__fastcall*)(void* cweapon);
using FnBuildShotEventFlags = void (__fastcall*)(void* shotEvent, void* cweapon, void* weaponInfo);

struct TimingEntryRaw {
    uint32_t hash = 0;
    float delaySec = 0.0f;
    float blendSec = 0.0f;
    float valC = 0.0f;
    uint64_t val10 = 0;
};
static_assert(sizeof(TimingEntryRaw) == 0x18, "TimingEntryRaw must match 24-byte TimingEntry");

int g_fireBurstHookId = 0;
int g_resolveTimingHookId = 0;
int g_cgCondHookId = 0;
int g_cwSetupHookId = 0;
int g_buildFlagsHookId = 0;

FnWeaponFireBurst g_origWeaponFireBurst = nullptr;
FnGetEffectiveBurst g_fnGetEffectiveBurst = nullptr;
FnResolveTimingEntry g_origResolveTimingEntry = nullptr;
FnControlGraphCond g_origControlGraphCond = nullptr;
FnCWeaponPoolLookup g_fnCWeaponPoolLookup = nullptr;
FnCWeaponSetup g_origCWeaponSetup = nullptr;
FnBuildShotEventFlags g_origBuildShotEventFlags = nullptr;

SRWLOCK g_es18TimingLock = SRWLOCK_INIT;
TimingEntryRaw* g_es18TimingEntry = nullptr;
void* g_es18TimingOrigPtr = nullptr;
float g_lastLoggedEs18Delay = -1.0f;

bool g_loggedFireShot[kWeaponCount]{};
bool g_loggedEs18Setup = false;
volatile uint32_t g_hookTailGuard = 0;

void logf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logLine(buf);
}

int findWeaponIndexByHash(uint32_t h) {
    if (h == 0) return -1;
    for (int i = 0; i < kWeaponCount; ++i) {
        if (kWeaponConfigs[i].specHash == h) {
            return i;
        }
    }
    return -1;
}

const char* modeLabelUpper(int mode) {
    switch (mode) {
    case MODE_FULL_AUTO: return "FULL-AUTO";
    case MODE_BURST:     return "3-ROUND BURST";
    default:             return "UNKNOWN";
    }
}

int clampFireMode(int mode) {
    return (mode == MODE_BURST) ? MODE_BURST : MODE_FULL_AUTO;
}

void initIniPath() {
    wchar_t modPath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(g_module, modPath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        g_iniPath[0] = L'\0';
        return;
    }
    wchar_t* slash = std::wcsrchr(modPath, L'\\');
    if (slash) {
        *(slash + 1) = L'\0';
        std::swprintf(g_iniPath, MAX_PATH, L"%lsBurstFullAuto.ini", modPath);
    }
}

void resolveOptionalViceHookApis() {
    if (g_vhApisResolved) return;
    g_vhApisResolved = true;
    HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
    if (!vh) return;
    g_fnKeyIsDown      = reinterpret_cast<FnKeyIsDown>(GetProcAddress(vh, "keyIsDown"));
    g_fnGameState      = reinterpret_cast<FnGameState>(GetProcAddress(vh, "gameState"));
    g_fnHudNotice      = reinterpret_cast<FnHudNotice>(GetProcAddress(vh, "hudNotice"));
    g_fnHudNoticeClear = reinterpret_cast<FnHudNoticeClear>(GetProcAddress(vh, "hudNoticeClear"));
    g_fnPedAmmo        = reinterpret_cast<FnPedAmmo>(GetProcAddress(vh, "pedAmmo"));
    g_fnInputClaim     = reinterpret_cast<FnInputClaim>(GetProcAddress(vh, "inputClaim"));
    g_fnInputRelease   = reinterpret_cast<FnInputRelease>(GetProcAddress(vh, "inputRelease"));
}

int activePcToggleVk() {
    if (g_pcCustomVk > 0 && g_pcCustomVk <= 254) {
        return g_pcCustomVk;
    }
    if (g_pcKeyPreset >= 0 && g_pcKeyPreset < kPcKeyPresetCount) {
        return kPcKeyPresets[g_pcKeyPreset].vk;
    }
    return 'B';
}

const char* activePcKeyLabel() {
    if (g_pcCustomVk > 0 && g_pcCustomVk <= 254) {
        return "Custom Key";
    }
    if (g_pcKeyPreset >= 0 && g_pcKeyPreset < kPcKeyPresetCount) {
        return kPcKeyPresets[g_pcKeyPreset].name;
    }
    return "B";
}

void refreshInputClaim() {
    resolveOptionalViceHookApis();
    if (g_inputClaimId > 0 && g_fnInputRelease) {
        g_fnInputRelease(g_inputClaimId);
        g_inputClaimId = 0;
    }
    const int vk = activePcToggleVk();
    g_watchedPcVk.store(vk, std::memory_order_relaxed);
    if (!g_aimToggleEnabled || vk <= 0 || !g_fnInputClaim) {
        return;
    }
    const int claimVk = (vk == VK_LCONTROL || vk == VK_RCONTROL) ? VK_CONTROL : vk;
    if (g_pcRequireAim) {
        const int keys[2] = { VK_RBUTTON, claimVk };
        g_inputClaimId = g_fnInputClaim(g_module, "BurstFullAuto", keys, 2, "Burst Firing Mode (Aim+Key)");
    } else {
        const int keys[1] = { claimVk };
        g_inputClaimId = g_fnInputClaim(g_module, "BurstFullAuto", keys, 1, "Burst Firing Mode");
    }
}

float readIniFloat(const wchar_t* key, float defVal) {
    if (g_iniPath[0] == L'\0') return defVal;
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"BurstFullAuto", key, L"0.0", buf, 64, g_iniPath);
    double parsed = std::wcstod(buf, nullptr);
    if (std::isfinite(parsed) && parsed >= 0.01 && parsed <= 5.0) {
        return static_cast<float>(parsed);
    }
    return defVal;
}

void loadIni() {
    if (g_iniPath[0] == L'\0') return;
    for (int i = 0; i < kWeaponCount; ++i) {
        wchar_t keyW[64] = {};
        std::swprintf(keyW, 64, L"%hs", kWeaponConfigs[i].iniModeKey);
        g_weapons[i].mode = clampFireMode(
            static_cast<int>(GetPrivateProfileIntW(L"BurstFullAuto", keyW, MODE_FULL_AUTO, g_iniPath)));

        if (kWeaponConfigs[i].iniRpmPresetKey) {
            wchar_t rpmKeyW[64] = {};
            std::swprintf(rpmKeyW, 64, L"%hs", kWeaponConfigs[i].iniRpmPresetKey);
            int preset = static_cast<int>(GetPrivateProfileIntW(L"BurstFullAuto", rpmKeyW, 0, g_iniPath));
            if (preset < 0 || preset >= kWeaponConfigs[i].rpmPresetCount) preset = 0;
            g_weapons[i].rpmPreset = preset;
        }
        if (kWeaponConfigs[i].iniDelayKey) {
            wchar_t delayKeyW[64] = {};
            std::swprintf(delayKeyW, 64, L"%hs", kWeaponConfigs[i].iniDelayKey);
            g_weapons[i].customDelaySec = readIniFloat(delayKeyW, 0.0f);
        }
    }

    int cycle = static_cast<int>(GetPrivateProfileIntW(L"BurstFullAuto", L"ModeCycle", CYCLE_3_MODES, g_iniPath));
    if (cycle < 0 || cycle >= kCycleStyleCount) cycle = CYCLE_3_MODES;
    g_cycleStyle = cycle;

    g_notify = GetPrivateProfileIntW(L"BurstFullAuto", L"Notify", 1, g_iniPath) != 0;

    int nStyle = static_cast<int>(GetPrivateProfileIntW(L"BurstFullAuto", L"NotifyStyle", NOTIFY_TOAST, g_iniPath));
    if (nStyle < 0 || nStyle >= kNotifyStyleCount) nStyle = NOTIFY_TOAST;
    g_notifyStyle = nStyle;

    g_aimToggleEnabled  = GetPrivateProfileIntW(L"BurstFullAuto", L"AimToggle", 1, g_iniPath) != 0;
    g_requireTargetHeld = GetPrivateProfileIntW(L"BurstFullAuto", L"RequireTargetEquipped", 1, g_iniPath) != 0;
    g_pcRequireAim      = GetPrivateProfileIntW(L"BurstFullAuto", L"PcRequireAim", 1, g_iniPath) != 0;

    int keyPreset = static_cast<int>(GetPrivateProfileIntW(L"BurstFullAuto", L"PcKeyPreset", 0, g_iniPath));
    if (keyPreset < 0 || keyPreset >= kPcKeyPresetCount) keyPreset = 0;
    g_pcKeyPreset = keyPreset;

    wchar_t customKeyBuf[32] = {};
    GetPrivateProfileStringW(L"BurstFullAuto", L"PcCustomKey", L"0", customKeyBuf, 32, g_iniPath);
    long parsedVk = std::wcstol(customKeyBuf, nullptr, 0);
    g_pcCustomVk = (parsedVk > 0 && parsedVk <= 254) ? static_cast<int>(parsedVk) : 0;

    g_watchedPcVk.store(activePcToggleVk(), std::memory_order_relaxed);
}

void writeIniInt(const wchar_t* key, int value) {
    wchar_t num[32];
    std::swprintf(num, 32, L"%d", value);
    WritePrivateProfileStringW(L"BurstFullAuto", key, num, g_iniPath);
}

void saveIni() {
    if (g_iniPath[0] == L'\0') return;
    for (int i = 0; i < kWeaponCount; ++i) {
        wchar_t keyW[64] = {};
        std::swprintf(keyW, 64, L"%hs", kWeaponConfigs[i].iniModeKey);
        writeIniInt(keyW, g_weapons[i].mode);

        if (kWeaponConfigs[i].iniRpmPresetKey) {
            wchar_t rpmKeyW[64] = {};
            std::swprintf(rpmKeyW, 64, L"%hs", kWeaponConfigs[i].iniRpmPresetKey);
            writeIniInt(rpmKeyW, g_weapons[i].rpmPreset);
        }
    }
    writeIniInt(L"ModeCycle", g_cycleStyle);
    writeIniInt(L"Notify", g_notify ? 1 : 0);
    writeIniInt(L"NotifyStyle", g_notifyStyle);
    writeIniInt(L"AimToggle", g_aimToggleEnabled ? 1 : 0);
    writeIniInt(L"RequireTargetEquipped", g_requireTargetHeld ? 1 : 0);
    writeIniInt(L"PcRequireAim", g_pcRequireAim ? 1 : 0);
    writeIniInt(L"PcKeyPreset", g_pcKeyPreset);
}

bool resolveEngineFunctions() {
    if (g_fnGetWeaponInfo && g_fnTimingMapLookup && g_fnGetTimings) {
        return true;
    }

    int count = 0;
    void* getInfoPtr = patternFind(kSigGetWeaponInfo, &count);
    if (!getInfoPtr || count != 1) {
        if (!g_patternsFailedLogged) {
            logf("[BurstFullAuto] ERROR: GetWeaponInfo signature failed (ptr=%p count=%d build=%u)",
                 getInfoPtr, count, getGameVersion());
            g_patternsFailedLogged = true;
        }
        return false;
    }

    count = 0;
    uintptr_t callsite = reinterpret_cast<uintptr_t>(patternFind(kSigTimingCallsite, &count));
    if (!callsite || count != 1) {
        if (!g_patternsFailedLogged) {
            logf("[BurstFullAuto] ERROR: TimingCallsite signature failed (ptr=%p count=%d)",
                 reinterpret_cast<void*>(callsite), count);
            g_patternsFailedLogged = true;
        }
        return false;
    }

    uint8_t callBytes[5] = {};
    if (!memRead(reinterpret_cast<const void*>(callsite + 9), callBytes, sizeof(callBytes)) || callBytes[0] != 0xE8) {
        if (!g_patternsFailedLogged) {
            logf("[BurstFullAuto] ERROR: Expected CALL rel32 at timing callsite+9");
            g_patternsFailedLogged = true;
        }
        return false;
    }
    int32_t rel1 = 0;
    std::memcpy(&rel1, callBytes + 1, sizeof(rel1));
    uintptr_t lookupAddr = (callsite + 14) + static_cast<int64_t>(rel1);

    uint8_t prologLookup[4] = {};
    if (!memRead(reinterpret_cast<const void*>(lookupAddr), prologLookup, sizeof(prologLookup)) ||
        prologLookup[0] != 0x56 || prologLookup[1] != 0x57 || prologLookup[2] != 0x53 || prologLookup[3] != 0x48) {
        if (!g_patternsFailedLogged) {
            logf("[BurstFullAuto] ERROR: Unexpected TimingMapLookup prologue at %p", reinterpret_cast<void*>(lookupAddr));
            g_patternsFailedLogged = true;
        }
        return false;
    }

    uintptr_t getTimingsAddr = 0;
    uint8_t lookupWindow[0x90] = {};
    if (memRead(reinterpret_cast<const void*>(lookupAddr), lookupWindow, sizeof(lookupWindow))) {
        if (lookupWindow[0x6B] == 0xE8) {
            int32_t rel2 = 0;
            std::memcpy(&rel2, lookupWindow + 0x6C, sizeof(rel2));
            getTimingsAddr = (lookupAddr + 0x6B + 5) + static_cast<int64_t>(rel2);
        } else {
            for (size_t i = 0x50; i + 12 < sizeof(lookupWindow); ++i) {
                if (lookupWindow[i] == 0x8B && lookupWindow[i + 1] == 0x48 && lookupWindow[i + 2] == 0x0C &&
                    lookupWindow[i + 3] == 0x85 && lookupWindow[i + 4] == 0xC9 && lookupWindow[i + 5] == 0x74 &&
                    lookupWindow[i + 7] == 0xE8) {
                    int32_t rel2 = 0;
                    std::memcpy(&rel2, lookupWindow + i + 8, sizeof(rel2));
                    getTimingsAddr = (lookupAddr + i + 7 + 5) + static_cast<int64_t>(rel2);
                    break;
                }
            }
        }
    }

    uint8_t prologTimings[4] = {};
    if (!getTimingsAddr ||
        !memRead(reinterpret_cast<const void*>(getTimingsAddr), prologTimings, sizeof(prologTimings)) ||
        prologTimings[0] != 0x56 || prologTimings[1] != 0x48 || prologTimings[2] != 0x8B || prologTimings[3] != 0x05) {
        if (!g_patternsFailedLogged) {
            logf("[BurstFullAuto] ERROR: Could not resolve GetWeaponControlGraphTimings (addr=%p)",
                 reinterpret_cast<void*>(getTimingsAddr));
            g_patternsFailedLogged = true;
        }
        return false;
    }

    g_fnGetWeaponInfo   = reinterpret_cast<FnGetWeaponInfo>(getInfoPtr);
    g_fnTimingMapLookup = reinterpret_cast<FnTimingMapLookup>(lookupAddr);
    g_fnGetTimings      = reinterpret_cast<FnGetControlGraphTimings>(getTimingsAddr);

    logf("[BurstFullAuto] Resolved engine helpers: GetWeaponInfo=%p TimingMapLookup=%p GetTimings=%p (build=%u)",
         getInfoPtr, reinterpret_cast<void*>(lookupAddr), reinterpret_cast<void*>(getTimingsAddr), getGameVersion());
    return true;
}

bool readStructBlock(void* objPtr, bool vanillaAuto, StructBlockState& out, bool isSpecBlock = true) {
    if (!objPtr) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(objPtr);

    uintptr_t dataPtr = 0;
    uint32_t h20 = 0;
    if (!memRead(base + kOffsetDataPtr, &dataPtr, sizeof(dataPtr)) ||
        !memRead(base + kOffsetNameHash, &h20, sizeof(h20)) ||
        dataPtr < 0x10000) {
        return false;
    }

    const uintptr_t flagsBase = isSpecBlock
        ? (reinterpret_cast<uintptr_t>(base) + kOffsetFlagsByte0)
        : (dataPtr + kOffsetParentDataFlagsByte0);
    const auto* flagsPtr = reinterpret_cast<const uint8_t*>(flagsBase);

    uint8_t b0 = 0, b4 = 0, b5 = 0;
    if (!memRead(flagsPtr + 0, &b0, sizeof(b0)) ||
        !memRead(flagsPtr + 4, &b4, sizeof(b4)) ||
        !memRead(flagsPtr + 5, &b5, sizeof(b5))) {
        return false;
    }

    uint32_t burst = 0;
    float burstDelay = 0.0f;
    const uintptr_t burstAddr = dataPtr + kOffsetDataBurstCount;
    const uintptr_t burstDelayAddr = dataPtr + kOffsetDataBurstDelay;
    if (!memRead(reinterpret_cast<const void*>(burstAddr), &burst, sizeof(burst)) || burst > 20u ||
        !memRead(reinterpret_cast<const void*>(burstDelayAddr), &burstDelay, sizeof(burstDelay))) {
        return false;
    }

    out.objPtr        = objPtr;
    out.burstAddr     = burstAddr;
    out.burstDelayAddr = burstDelayAddr;
    out.flagsBaseAddr = flagsBase;
    out.hash20    = h20;
    out.origBurst = burst;
    out.origBurstDelay = (std::isfinite(burstDelay) && burstDelay >= 0.0f && burstDelay <= 5.0f) ? burstDelay : 0.0f;
    if (vanillaAuto) {
        out.origB0 = static_cast<uint8_t>(b0 | kFlagBitAutomatic);
        out.origB4 = static_cast<uint8_t>(b4 & ~kFlagBitSemiAuto);
        out.origB5 = static_cast<uint8_t>(b5 | kFlagBitAutoRumble);
    } else {
        out.origB0 = static_cast<uint8_t>(b0 & ~kFlagBitAutomatic);
        out.origB4 = static_cast<uint8_t>(b4 | kFlagBitSemiAuto);
        out.origB5 = static_cast<uint8_t>(b5 & ~kFlagBitAutoRumble);
    }
    out.valid = true;
    return true;
}

void discoverWeapon(int idx) {
    WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (st.resolved || !g_fnGetWeaponInfo) return;

    void* obj = g_fnGetWeaponInfo(cfg.specHash);
    if (!obj) {
        ++st.nullTicks;
        if (!st.loggedNull && st.nullTicks >= 10) {
            logf("[BurstFullAuto] Lookup %s (0x%08X) -> NULL", cfg.name, cfg.specHash);
            st.loggedNull = true;
        }
        return;
    }

    StructBlockState specBlock{};
    if (!readStructBlock(obj, cfg.vanillaAuto, specBlock) || specBlock.hash20 != cfg.specHash) {
        if (!st.loggedLookup) {
            logf("[BurstFullAuto] Lookup %s (0x%08X) -> ptr=%p hash=0x%08X (layout invalid)",
                 cfg.name, cfg.specHash, obj, specBlock.hash20);
            st.loggedLookup = true;
        }
        return;
    }

    st.spec = specBlock;

    if (cfg.parentIsUnique || idx == WEP_ES18) {
        uintptr_t parentPtr = 0;
        if (memRead(reinterpret_cast<const uint8_t*>(obj) + kOffsetParentInfoPtr, &parentPtr, sizeof(parentPtr)) &&
            parentPtr >= 0x10000) {
            readStructBlock(reinterpret_cast<void*>(parentPtr), cfg.vanillaAuto, st.parent, false);
        }
    }

    uint32_t observedBurst = cfg.parentIsUnique ? (st.parent.valid ? st.parent.origBurst : 0u) : st.spec.origBurst;
    if (observedBurst == 0u) {
        observedBurst = st.spec.origBurst != 0u ? st.spec.origBurst : cfg.defaultBurstCount;
    }
    st.effectiveOrigBurst = observedBurst;
    st.resolved = true;

    if (!st.loggedLookup) {
        st.loggedLookup = true;
        logf("[BurstFullAuto] Resolved %s (0x%08X): spec=%p burstAddr=%p(orig=%u) b74=0x%02X b78=0x%02X b79=0x%02X | parent(%s)=%p burstAddr=%p(orig=%u)",
             cfg.name, cfg.specHash, st.spec.objPtr,
             reinterpret_cast<void*>(st.spec.burstAddr), st.spec.origBurst,
             st.spec.origB0, st.spec.origB4, st.spec.origB5,
             cfg.parentIsUnique ? "owned" : "shared-untouched",
             st.parent.objPtr, reinterpret_cast<void*>(st.parent.burstAddr), st.parent.origBurst);
    }
}

void resolveWeaponTiming(int idx) {
    WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (cfg.timingsShared || cfg.timingsHash == 0u) return;
    if (!g_fnGetTimings || !g_fnTimingMapLookup) return;

    void* timingsObj = g_fnGetTimings(cfg.timingsHash);
    if (!timingsObj) return;

    uint32_t hashCheck = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(timingsObj) + 8, &hashCheck, sizeof(hashCheck)) ||
        hashCheck != cfg.timingsHash) {
        return;
    }

    void* timingVal = g_fnTimingMapLookup(timingsObj, kTimingKeyShotDelay);
    if (!timingVal) return;

    uintptr_t defaultEntry = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(timingVal) + 8, &defaultEntry, sizeof(defaultEntry)) ||
        defaultEntry == 0) {
        return;
    }

    void* delayAddr = reinterpret_cast<void*>(defaultEntry + 4);
    float curDelay = 0.0f;
    if (!memRead(delayAddr, &curDelay, sizeof(curDelay)) || !std::isfinite(curDelay) ||
        curDelay < 0.01f || curDelay > 5.0f) {
        return;
    }

    if (!st.timing.valid || st.timing.delayAddr != delayAddr) {
        st.timing.delayAddr = delayAddr;
        st.timing.origDelaySec = curDelay;
        st.timing.valid = true;
    }
}

void computeTargetFlagsAndBurst(const WeaponConfig& cfg, const WeaponRuntimeState& st,
                                const StructBlockState& block, bool isSpecBlock, int mode,
                                uint32_t& outBurst, uint8_t& outB0, uint8_t& outB4, uint8_t& outB5) {
    // Keep stock BurstCount (3) on Heathen/DSG in both Full-Auto and Burst so ControlGraph stays in the 1->7 fire loop.
    // On ES18 (parentIsUnique == false), Full-Auto sets Spec BurstCount=0 (matching pistol_polymer) while ParentInfo is temporarily Auto.
    if (!cfg.parentIsUnique) {
        outBurst = isSpecBlock ? ((mode == MODE_FULL_AUTO) ? 0u : st.effectiveOrigBurst) : block.origBurst;
    } else {
        outBurst = isSpecBlock ? block.origBurst : st.effectiveOrigBurst;
    }

    if (mode == MODE_FULL_AUTO) {
        outB0 = static_cast<uint8_t>(block.origB0 | kFlagBitAutomatic);
        outB4 = static_cast<uint8_t>(block.origB4 & ~kFlagBitSemiAuto);
        outB5 = static_cast<uint8_t>(block.origB5 | kFlagBitAutoRumble);
    } else {
        outB0 = block.origB0;
        outB4 = block.origB4;
        outB5 = block.origB5;
    }
}

bool applyStructBlockMode(const WeaponConfig& cfg, const WeaponRuntimeState& st,
                          const StructBlockState& block, bool isSpecBlock, int mode,
                          bool logAction, const char* tag) {
    if (!block.valid || !block.objPtr || !block.burstAddr || !block.flagsBaseAddr) return false;

    uint32_t wantBurst = 0u;
    uint8_t wantB0 = 0, wantB4 = 0, wantB5 = 0;
    computeTargetFlagsAndBurst(cfg, st, block, isSpecBlock, mode, wantBurst, wantB0, wantB4, wantB5);

    auto* pFlags = reinterpret_cast<uint8_t*>(block.flagsBaseAddr);
    auto* pBurst = reinterpret_cast<uint32_t*>(block.burstAddr);

    uint32_t curBurst = 0u;
    uint8_t curB0 = 0, curB4 = 0, curB5 = 0;
    if (!memRead(pBurst, &curBurst, sizeof(curBurst)) ||
        !memRead(pFlags + 0, &curB0, 1) ||
        !memRead(pFlags + 4, &curB4, 1) ||
        !memRead(pFlags + 5, &curB5, 1)) {
        return false;
    }

    if (curBurst == wantBurst && curB0 == wantB0 && curB4 == wantB4 && curB5 == wantB5) {
        // Still keep [SpecData+0x44] (_0xD7D53058) synced for ES18 Spec
        if (!cfg.parentIsUnique && isSpecBlock && block.burstDelayAddr) {
            float wantDelay = (mode == MODE_FULL_AUTO) ? 0.0f : block.origBurstDelay;
            float curDelay = 0.0f;
            if (memRead(reinterpret_cast<const void*>(block.burstDelayAddr), &curDelay, sizeof(curDelay)) &&
                std::fabs(curDelay - wantDelay) >= 0.0001f) {
                memWrite(reinterpret_cast<void*>(block.burstDelayAddr), &wantDelay, sizeof(wantDelay));
            }
        }
        return true;
    }

    BOOL okBurst = (curBurst == wantBurst) ? TRUE : memWrite(pBurst, &wantBurst, sizeof(wantBurst));
    BOOL ok0     = (curB0 == wantB0)       ? TRUE : memWrite(pFlags + 0, &wantB0, 1);
    BOOL ok4     = (curB4 == wantB4)       ? TRUE : memWrite(pFlags + 4, &wantB4, 1);
    BOOL ok5     = (curB5 == wantB5)       ? TRUE : memWrite(pFlags + 5, &wantB5, 1);
    if (!cfg.parentIsUnique && isSpecBlock && block.burstDelayAddr) {
        float wantDelay = (mode == MODE_FULL_AUTO) ? 0.0f : block.origBurstDelay;
        memWrite(reinterpret_cast<void*>(block.burstDelayAddr), &wantDelay, sizeof(wantDelay));
    }

    if (!okBurst || !ok0 || !ok4 || !ok5) {
        if (logAction) {
            logf("[BurstFullAuto] ERROR: memWrite failed on %s (%s) okB=%d ok0=%d ok4=%d ok5=%d",
                 cfg.name, tag, okBurst, ok0, ok4, ok5);
        }
        return false;
    }

    if (logAction) {
        logf("[BurstFullAuto] %s (%s) -> %s | burst=%u->%u flags=(0x%02X,0x%02X,0x%02X)->(0x%02X,0x%02X,0x%02X)",
             cfg.name, tag, modeLabelUpper(mode),
             curBurst, wantBurst, curB0, curB4, curB5, wantB0, wantB4, wantB5);
    }
    return true;
}

bool applyWeaponMode(int idx, int heldIdx, bool logAction) {
    WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    const bool wasResolved = st.resolved;
    discoverWeapon(idx);
    if (!st.resolved) return false;

    const bool effectiveLog = logAction || !wasResolved;
    bool ok = applyStructBlockMode(cfg, st, st.spec, true, st.mode, effectiveLog, "Spec");
    if (cfg.parentIsUnique && st.parent.valid) {
        ok = applyStructBlockMode(cfg, st, st.parent, false, st.mode, effectiveLog, "ParentInfo") && ok;
    } else if (idx == WEP_ES18 && st.parent.valid) {
        const int parentMode = (heldIdx == WEP_ES18 && st.mode == MODE_FULL_AUTO) ? MODE_FULL_AUTO : MODE_BURST;
        ok = applyStructBlockMode(cfg, st, st.parent, false, parentMode, false, "SharedParent") && ok;
    }
    return ok;
}

float desiredCustomDelaySec(int idx) {
    if (idx < 0 || idx >= kWeaponCount) return 0.0f;
    const WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (st.mode != MODE_FULL_AUTO) {
        return 0.0f;
    }
    if (st.customDelaySec >= 0.01f && st.customDelaySec <= 5.0f) {
        return st.customDelaySec;
    }
    if (st.rpmPreset > 0 && cfg.rpmPresets && st.rpmPreset < cfg.rpmPresetCount) {
        const float d = cfg.rpmPresets[st.rpmPreset].delaySec;
        if (d >= 0.01f) return d;
    }
    return 0.0f;
}

float desiredWeaponDelaySec(int idx) {
    const WeaponRuntimeState& st = g_weapons[idx];
    if (!st.timing.valid) return 0.0f;

    const float custom = desiredCustomDelaySec(idx);
    return (custom >= 0.01f) ? custom : st.timing.origDelaySec;
}

int displayWeaponRpm(int idx) {
    const WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (st.customDelaySec >= 0.01f && st.customDelaySec <= 5.0f) {
        return static_cast<int>(60.0f / st.customDelaySec + 0.5f);
    }
    if (st.rpmPreset > 0 && cfg.rpmPresets && st.rpmPreset < cfg.rpmPresetCount) {
        return cfg.rpmPresets[st.rpmPreset].rpmLabel;
    }
    if (st.timing.valid && st.timing.origDelaySec > 0.005f) {
        return static_cast<int>(60.0f / st.timing.origDelaySec + 0.5f);
    }
    return cfg.defaultStockRpm;
}

void applyWeaponTiming(int idx, int /*heldIdx*/, bool logAction) {
    WeaponRuntimeState& st = g_weapons[idx];
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (cfg.timingsShared || cfg.timingsHash == 0u) {
        // ES18 shares 0xFB1CB0EC with other pistols; per-weapon ROF overrides run in hookResolveTimingEntry.
        return;
    }

    const bool hasCustomDelay = (st.customDelaySec >= 0.01f && st.customDelaySec <= 5.0f) || (st.rpmPreset > 0);
    if (!st.timing.valid && !hasCustomDelay) {
        return;
    }

    if (!st.timing.valid) {
        resolveWeaponTiming(idx);
    }
    if (!st.timing.valid || !st.timing.delayAddr) return;

    float curDelay = 0.0f;
    if (!memRead(st.timing.delayAddr, &curDelay, sizeof(curDelay)) || !std::isfinite(curDelay)) {
        return;
    }

    float wantDelay = desiredWeaponDelaySec(idx);
    if (std::fabs(curDelay - wantDelay) < 0.0001f) {
        return;
    }

    if (memWrite(st.timing.delayAddr, &wantDelay, sizeof(wantDelay)) && logAction) {
        logf("[BurstFullAuto] %s timing=%p: %.4fs -> %.4fs (~%d RPM)",
             cfg.name, st.timing.delayAddr, curDelay, wantDelay,
             static_cast<int>(60.0f / wantDelay + 0.5f));
    }
}

void applyAll(int heldIdx, bool logAction) {
    if (!resolveEngineFunctions()) return;

    int anyOkCount = 0;
    bool anyFullAuto = false;
    for (int i = 0; i < kWeaponCount; ++i) {
        if (applyWeaponMode(i, heldIdx, logAction)) {
            ++anyOkCount;
            if (g_weapons[i].mode == MODE_FULL_AUTO) {
                anyFullAuto = true;
            }
        }
        applyWeaponTiming(i, heldIdx, logAction);
    }

    if (anyOkCount == kWeaponCount && !g_notifiedActive) {
        g_notifiedActive = true;
        if (g_notify && anyFullAuto) {
            showNotification("Burst Full-Auto: Active (Heathen, DSG & ES18)");
        }
    }
}

void onKeyEvent(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                BOOL /*isWithAlt*/, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;
    const int watched = g_watchedPcVk.load(std::memory_order_relaxed);
    if (watched > 0 &&
        (static_cast<int>(key) == watched ||
         (watched == VK_LCONTROL && static_cast<int>(key) == VK_CONTROL))) {
        g_pcKeyHandlerEdge.store(true, std::memory_order_relaxed);
    }
}

bool safeKeyIsDown(int vk) {
    if (vk <= 0 || vk > 254) return false;
    resolveOptionalViceHookApis();
    if (g_fnKeyIsDown) {
        return g_fnKeyIsDown(vk) != FALSE;
    }
    if (!gameInView()) return false;
    using FnGetAsyncKeyState = SHORT (WINAPI*)(int);
    static const FnGetAsyncKeyState fnAsync = []() -> FnGetAsyncKeyState {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        return u32 ? reinterpret_cast<FnGetAsyncKeyState>(GetProcAddress(u32, "GetAsyncKeyState")) : nullptr;
    }();
    return fnAsync ? ((fnAsync(vk) & 0x8000) != 0) : false;
}

const char* currentPlatformHint() {
    const int padKind = getPadKind();
    if (padKind == VH_PAD_PLAYSTATION) return "PS L2+L3";
    if (padKind == VH_PAD_XBOX) return "Xbox LT+LS";
    if (padKind == VH_PAD_OTHER) return "Pad Aim+L3";
    return activePcKeyLabel();
}

void triggerModeBanner(int mode, const char* msg, const char* hint) {
    const ULONGLONG now = GetTickCount64();
    g_bannerUntilMs = now + kBannerDurationMs;
    g_bannerMode = mode;
    std::snprintf(g_bannerText, sizeof(g_bannerText), "%s", msg);
    std::snprintf(g_bannerHint, sizeof(g_bannerHint), "%s", hint ? hint : "");
}

void renderModeBannerFrame() {
    const ULONGLONG now = GetTickCount64();
    if (now >= g_bannerUntilMs || g_bannerText[0] == '\0') return;
    if (!gameInView()) return;

    const ULONGLONG remaining = g_bannerUntilMs - now;
    float alpha = 1.0f;
    if (remaining < 450u) {
        alpha = static_cast<float>(remaining) / 450.0f;
    }
    const uint32_t bgAlpha  = static_cast<uint32_t>(alpha * 218.0f) & 0xFFu;
    const uint32_t fgAlpha  = static_cast<uint32_t>(alpha * 255.0f) & 0xFFu;
    const uint32_t subAlpha = static_cast<uint32_t>(alpha * 185.0f) & 0xFFu;

    uint32_t accentRgb = 0xF59E0B00u; // Amber Gold = Full-Auto
    if (g_bannerMode == MODE_BURST) {
        accentRgb = 0x10B98100u;      // Emerald Green = 3-Round Burst
    }

    const uint32_t bgRgba     = 0x0E121800u | bgAlpha;
    const uint32_t accentRgba = accentRgb | fgAlpha;
    const uint32_t textRgba   = 0xFFFFFF00u | fgAlpha;
    const uint32_t hintRgba   = 0xCBD5E100u | subAlpha;

    const float textW = getTextWidth(g_bannerText, 0.021f);
    const float w = (textW > 0.02f ? textW : 0.22f) + 0.045f;
    const float h = 0.056f;
    const float x = 0.5f - (w * 0.5f);
    const float y = 0.80f;

    drawRect(x, y, w, h, bgRgba);
    drawRect(x, y, 0.0045f, h, accentRgba);
    drawText(g_bannerText, 0.5f, y + 0.008f, 0.021f, textRgba, 1);

    if (g_bannerHint[0] != '\0') {
        char sub[96];
        std::snprintf(sub, sizeof(sub), "Toggle: %s  |  PC: %s",
                      currentPlatformHint(), activePcKeyLabel());
        drawText(sub, 0.5f, y + 0.034f, 0.014f, hintRgba, 1);
    }
}

void formatFireModeText(int weaponIdx, int mode, char* toastOut, size_t toastCap,
                        char* bannerOut, size_t bannerCap) {
    const char* name = (weaponIdx >= 0 && weaponIdx < kWeaponCount)
                           ? kWeaponConfigs[weaponIdx].name
                           : "All Burst Weapons";
    const char* shortName = (weaponIdx >= 0 && weaponIdx < kWeaponCount)
                                ? kWeaponConfigs[weaponIdx].shortName
                                : "BURST WEAPONS";

    if (mode == MODE_FULL_AUTO) {
        if (weaponIdx >= 0 && weaponIdx < kWeaponCount) {
            const int rpm = displayWeaponRpm(weaponIdx);
            if (rpm > 0) {
                std::snprintf(toastOut, toastCap, "%s: FULL-AUTO (%d RPM)", name, rpm);
                std::snprintf(bannerOut, bannerCap, "%s  |  FULL-AUTO (%d RPM)", shortName, rpm);
            } else {
                std::snprintf(toastOut, toastCap, "%s: FULL-AUTO", name);
                std::snprintf(bannerOut, bannerCap, "%s  |  FULL-AUTO", shortName);
            }
        } else {
            std::snprintf(toastOut, toastCap, "%s: FULL-AUTO", name);
            std::snprintf(bannerOut, bannerCap, "%s  |  FULL-AUTO", shortName);
        }
    } else {
        std::snprintf(toastOut, toastCap, "%s: 3-ROUND BURST", name);
        std::snprintf(bannerOut, bannerCap, "%s  |  3-ROUND BURST", shortName);
    }
}

void notifyFireModeChanged(int weaponIdx, int mode, const char* sourceHint) {
    if (!g_notify) return;

    char msg[128] = {};
    char bannerLine[128] = {};
    formatFireModeText(weaponIdx, mode, msg, sizeof(msg), bannerLine, sizeof(bannerLine));

    if (g_notifyStyle == NOTIFY_TOAST || g_notifyStyle == NOTIFY_BANNER_AND_TOAST) {
        showNotification(msg);
    }
    if (g_notifyStyle == NOTIFY_GAME_HUD) {
        resolveOptionalViceHookApis();
        if (g_fnHudNotice) {
            if (g_fnHudNoticeClear && g_lastHudNoticeId > 0) {
                g_fnHudNoticeClear(VH_NOTICE_TOAST, g_lastHudNoticeId);
            }
            g_lastHudNoticeId = g_fnHudNotice(VH_NOTICE_TOAST, msg, 2.5f);
            if (g_lastHudNoticeId <= 0) {
                showNotification(msg);
            }
        } else {
            showNotification(msg);
        }
    }
    if (g_notifyStyle == NOTIFY_BANNER || g_notifyStyle == NOTIFY_BANNER_AND_TOAST) {
        triggerModeBanner(mode, bannerLine, sourceHint);
    }
}

bool isGameplayInputReady() {
    if (!gameInView()) return false;
    resolveOptionalViceHookApis();
    if (g_fnGameState) {
        if ((g_fnGameState(nullptr) & kBlockedGameStates) != 0) {
            return false;
        }
    }
    const int playerIdx = PLAYER::GET_PLAYER_INDEX();
    if (!PLAYER::IS_PLAYER_PLAYING(playerIdx) || PLAYER::IS_PLAYER_DEAD(playerIdx)) {
        return false;
    }
    return true;
}

int getHeldTargetWeaponIndex(Ped me) {
    if (!me.valid()) return -1;

    const Hash heldHash = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(me);
    int idx = findWeaponIndexByHash(heldHash);
    if (idx >= 0) return idx;

    alignas(16) uint32_t curBuf0[4] = {};
    const BOOL ok0 = WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(curBuf0), 0, FALSE);
    const uint32_t cur0 = curBuf0[0];
    idx = findWeaponIndexByHash(cur0);
    if (idx >= 0) return idx;

    alignas(16) uint32_t curBuf1[4] = {};
    uint32_t cur1 = 0;
    if (!ok0 && cur0 == 0) {
        WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(curBuf1), 1, FALSE);
        cur1 = curBuf1[0];
        idx = findWeaponIndexByHash(cur1);
        if (idx >= 0) return idx;
    }

    const Entity wepEnt = WEAPON::GET_CURRENT_PED_WEAPON_ENTITY_INDEX(me, 0);
    const Hash unarmedHash = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(me);
    auto isOtherWeapon = [&](uint32_t h) {
        return h != 0 && h != unarmedHash && h != 0xA2719263u && findWeaponIndexByHash(h) < 0;
    };
    if (isOtherWeapon(heldHash) || isOtherWeapon(cur0) || isOtherWeapon(cur1) || !wepEnt.valid()) {
        return -1;
    }

    resolveOptionalViceHookApis();
    if (g_fnPedAmmo) {
        VhAmmo ammo[16] = {};
        const int count = g_fnPedAmmo(me, ammo, 16);
        int candidate = -1;
        int matchCount = 0;
        for (int i = 0; i < count && i < 16; ++i) {
            const int found = findWeaponIndexByHash(ammo[i].weapon);
            if (found >= 0) {
                candidate = found;
                ++matchCount;
            }
        }
        if (matchCount == 1) {
            return candidate;
        }
    }
    return -1;
}

bool isPlayerAiming(Ped me, bool inVehicle, const VhPad* pad, bool hasPad) {
    const int playerIdx = PLAYER::GET_PLAYER_INDEX();
    if (PLAYER::IS_PLAYER_FREE_AIMING(playerIdx) ||
        CAM::IS_AIM_CAM_ACTIVE() ||
        CAM::IS_FIRST_PERSON_AIM_CAM_ACTIVE() ||
        PED::IS_PED_AIMING_FROM_COVER(me) != 0) {
        return true;
    }
    if (!inVehicle) {
        if (hasPad && pad && pad->leftTrigger >= 64) {
            return true;
        }
        if (safeKeyIsDown(VK_RBUTTON)) {
            return true;
        }
    }
    return false;
}

int nextFireMode(int curMode) {
    return (curMode == MODE_FULL_AUTO) ? MODE_BURST : MODE_FULL_AUTO;
}

void applyFiringModeToggle(int heldIdx, const char* sourceLabel) {
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastToggleMs < kToggleDebounceMs) return;
    g_lastToggleMs = now;

    if (heldIdx >= 0 && heldIdx < kWeaponCount) {
        const int next = nextFireMode(g_weapons[heldIdx].mode);
        g_weapons[heldIdx].mode = next;
        g_notifiedActive = true;
        if (g_menuPage > 0 && g_weapons[heldIdx].menuItem >= 0) {
            menuItemSet(g_menuPage, g_weapons[heldIdx].menuItem, next);
        }
        saveIni();
        applyAll(heldIdx, true);
        notifyFireModeChanged(heldIdx, next, sourceLabel);
        logf("[BurstFullAuto] %s mode switched via %s -> %s",
             kWeaponConfigs[heldIdx].name, sourceLabel, modeLabelUpper(next));
    } else if (!g_requireTargetHeld) {
        const int next = nextFireMode(g_weapons[WEP_HEATHEN].mode);
        for (int i = 0; i < kWeaponCount; ++i) {
            g_weapons[i].mode = next;
            if (g_menuPage > 0 && g_weapons[i].menuItem >= 0) {
                menuItemSet(g_menuPage, g_weapons[i].menuItem, next);
            }
        }
        g_notifiedActive = true;
        saveIni();
        applyAll(-1, true);
        notifyFireModeChanged(-1, next, sourceLabel);
        logf("[BurstFullAuto] All burst weapons switched via %s -> %s",
             sourceLabel, modeLabelUpper(next));
    }
}

void resetInputTrackers() {
    g_l3Pending = false;
    g_l3TriggerConsumed = false;
    g_prevL3Down = false;
    g_prevR3Down = false;
    g_prevPcKeyDown = false;
    g_pcKeyHandlerEdge.store(false, std::memory_order_relaxed);
}

void pollTick(int heldIdx, bool gameplayReady, Ped me) {
    renderModeBannerFrame();

    if (!g_aimToggleEnabled || !gameplayReady || !me.valid()) {
        resetInputTrackers();
        return;
    }

    const bool hasTarget = g_requireTargetHeld ? (heldIdx >= 0) : true;
    const bool inVehicle = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) != FALSE;

    VhPad pad = {};
    const bool hasPad = getPadState(&pad) != FALSE;
    const bool aiming = isPlayerAiming(me, inVehicle, &pad, hasPad);
    const ULONGLONG now = GetTickCount64();

    // 1. Controller path (Xbox & PlayStation)
    if (hasPad) {
        const bool l3Down = (pad.buttons & kPadBtnLeftThumb) != 0;
        const bool r3Down = (pad.buttons & kPadBtnRightThumb) != 0;

        if (r3Down) {
            g_r3CooldownUntilMs = now + kR3CooldownMs;
            if (g_l3Pending) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
            }
        } else if (g_prevR3Down) {
            g_r3CooldownUntilMs = now + kR3CooldownMs;
        }

        const bool r3Blocked = r3Down || now < g_r3CooldownUntilMs;

        if (l3Down && !g_prevL3Down) {
            g_l3TriggerConsumed = false;
            if (aiming && hasTarget && !r3Blocked) {
                g_l3Pending = true;
                g_l3StartMs = now;
            }
        } else if (l3Down && g_l3Pending) {
            if (r3Blocked || !hasTarget) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
            } else if ((now - g_l3StartMs) >= kL3ChordWaitMs) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
                if (aiming) {
                    applyFiringModeToggle(heldIdx,
                        getPadKind() == VH_PAD_PLAYSTATION ? "PS Aim+L3" :
                        (getPadKind() == VH_PAD_XBOX ? "Xbox Aim+LS" : "Pad Aim+L3"));
                }
            }
        } else if (!l3Down && g_prevL3Down) {
            if (g_l3Pending && !g_l3TriggerConsumed && !r3Blocked && aiming && hasTarget) {
                g_l3Pending = false;
                applyFiringModeToggle(heldIdx,
                    getPadKind() == VH_PAD_PLAYSTATION ? "PS Aim+L3" :
                    (getPadKind() == VH_PAD_XBOX ? "Xbox Aim+LS" : "Pad Aim+L3"));
            }
            g_l3Pending = false;
            g_l3TriggerConsumed = false;
        }

        g_prevL3Down = l3Down;
        g_prevR3Down = r3Down;
    } else {
        g_prevL3Down = false;
        g_prevR3Down = false;
        g_l3Pending = false;
        g_l3TriggerConsumed = false;
    }

    // 2. PC Keyboard & Mouse path
    const int pcVk = activePcToggleVk();
    const bool handlerEdge = g_pcKeyHandlerEdge.exchange(false, std::memory_order_relaxed);
    const bool pcDown = (pcVk > 0) && safeKeyIsDown(pcVk);
    const bool pollEdge = pcDown && !g_prevPcKeyDown;
    g_prevPcKeyDown = pcDown;

    if (pcVk > 0 && (handlerEdge || pollEdge)) {
        const bool aimOk = !g_pcRequireAim || aiming;
        if (aimOk && hasTarget) {
            applyFiringModeToggle(heldIdx, g_pcRequireAim ? "PC Aim+Key" : "PC Key");
        }
    }
}

void onChoiceWeaponMode(int /*page*/, int /*item*/, int value, void* ctx) {
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(ctx));
    if (idx < 0 || idx >= kWeaponCount) return;

    g_weapons[idx].mode = clampFireMode(value);
    g_notifiedActive = true;
    saveIni();

    const Ped me = PLAYER::PLAYER_PED_ID();
    const int heldIdx = getHeldTargetWeaponIndex(me);
    applyAll(heldIdx, true);
    if (idx == WEP_ES18) {
        g_loggedFireShot[WEP_ES18] = false;
    }
    notifyFireModeChanged(idx, g_weapons[idx].mode, "ViceMenu");
}

void onChoiceWeaponRpm(int /*page*/, int /*item*/, int value, void* ctx) {
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(ctx));
    if (idx < 0 || idx >= kWeaponCount) {
        return;
    }
    const WeaponConfig& cfg = kWeaponConfigs[idx];
    if (!cfg.rpmPresets || value < 0 || value >= cfg.rpmPresetCount) {
        return;
    }

    g_weapons[idx].rpmPreset = value;
    g_weapons[idx].customDelaySec = 0.0f;
    if (idx == WEP_ES18) {
        g_lastLoggedEs18Delay = -1.0f;
        g_loggedFireShot[WEP_ES18] = false;
    }
    saveIni();

    const Ped me = PLAYER::PLAYER_PED_ID();
    const int heldIdx = getHeldTargetWeaponIndex(me);
    applyAll(heldIdx, true);
    logf("[BurstFullAuto] %s Full-Auto ROF -> %s", cfg.name, cfg.rpmPresets[value].name);
    if (g_notify) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "%s Full-Auto ROF: %s",
                      cfg.shortName, cfg.rpmPresets[value].name);
        showNotification(msg);
    }
}

void onChoiceCycleStyle(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kCycleStyleCount) return;
    g_cycleStyle = value;
    saveIni();
}

void onToggleAimShortcut(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_aimToggleEnabled = (value != 0);
    saveIni();
    refreshInputClaim();
}

void onChoicePcKey(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kPcKeyPresetCount) return;
    g_pcKeyPreset = value;
    g_pcCustomVk = 0;
    saveIni();
    refreshInputClaim();
}

void onTogglePcRequireAim(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_pcRequireAim = (value != 0);
    saveIni();
    refreshInputClaim();
}

void onChoiceNotifyStyle(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kNotifyStyleCount) return;
    g_notifyStyle = value;
    saveIni();
    const Ped me = PLAYER::PLAYER_PED_ID();
    int idx = getHeldTargetWeaponIndex(me);
    if (idx < 0) idx = WEP_HEATHEN;
    notifyFireModeChanged(idx, g_weapons[idx].mode, "Preview");
}

void onToggleRequireTarget(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_requireTargetHeld = (value != 0);
    saveIni();
}

void onInspectHeldWeapon(int /*page*/, int /*item*/, int /*value*/, void* /*ctx*/) {
    const Ped me = PLAYER::PLAYER_PED_ID();
    alignas(16) uint32_t wepOut[4] = {};
    BOOL ok = WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(wepOut), 0, TRUE);
    uint32_t wepHash = wepOut[0];
    if (!ok || !wepHash) {
        wepHash = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(me);
    }

    void* info = (g_fnGetWeaponInfo && wepHash) ? g_fnGetWeaponInfo(wepHash) : nullptr;
    uint32_t h20 = 0, specBurst = 0, parentBurst = 0;
    uintptr_t dataPtr = 0, parentPtr = 0, parentData = 0;
    uint8_t b74 = 0, b78 = 0, b79 = 0;

    if (info) {
        const auto* p = reinterpret_cast<const uint8_t*>(info);
        memRead(p + kOffsetNameHash, &h20, 4);
        memRead(p + kOffsetDataPtr, &dataPtr, sizeof(dataPtr));
        memRead(p + kOffsetParentInfoPtr, &parentPtr, sizeof(parentPtr));
        memRead(p + kOffsetFlagsByte0, &b74, 1);
        memRead(p + kOffsetFlagsByte4, &b78, 1);
        memRead(p + kOffsetFlagsByte5, &b79, 1);
        if (dataPtr >= 0x10000) {
            memRead(reinterpret_cast<const void*>(dataPtr + kOffsetDataBurstCount), &specBurst, 4);
        }
        if (parentPtr >= 0x10000) {
            memRead(reinterpret_cast<const uint8_t*>(parentPtr) + kOffsetDataPtr, &parentData, sizeof(parentData));
            if (parentData >= 0x10000) {
                memRead(reinterpret_cast<const void*>(parentData + kOffsetDataBurstCount), &parentBurst, 4);
            }
        }
    }

    char msg[240];
    std::snprintf(msg, sizeof(msg),
                  "Held=0x%08X [0x20]=0x%08X specBurst=%u parentBurst=%u flags=%02X/%02X/%02X",
                  wepHash, h20, specBurst, parentBurst, b74, b78, b79);
    logf("[BurstFullAuto] Inspect: %s", msg);
    showNotification(msg);
}

void setupMenu() {
    g_menuPage = menuPageAdd(g_module, "Burst Full-Auto Mod");
    if (g_menuPage <= 0) return;

    const char* modeOptions = "Full-Auto\n3-Round Burst";
    const char* labels[kWeaponCount] = {
        "Hillinger Heathen (AR)",
        "Deever Tech DSG (SMG)",
        "Girardi ES18 (Pistol)"
    };
    for (int i = 0; i < kWeaponCount; ++i) {
        VhMenuItem item{};
        item.size = sizeof(VhMenuItem);
        item.kind = VH_ITEM_CHOICE;
        item.label = labels[i];
        item.options = modeOptions;
        item.value = g_weapons[i].mode;
        item.callback = onChoiceWeaponMode;
        item.ctx = reinterpret_cast<void*>(static_cast<intptr_t>(i));
        g_weapons[i].menuItem = menuItemAdd(g_menuPage, &item);
    }

    for (int i = 0; i < kWeaponCount; ++i) {
        const WeaponConfig& cfg = kWeaponConfigs[i];
        if (!cfg.rpmPresets || !cfg.rpmMenuLabel || !cfg.rpmMenuOptions) continue;
        VhMenuItem rpmItem{};
        rpmItem.size = sizeof(VhMenuItem);
        rpmItem.kind = VH_ITEM_CHOICE;
        rpmItem.label = cfg.rpmMenuLabel;
        rpmItem.options = cfg.rpmMenuOptions;
        rpmItem.value = g_weapons[i].rpmPreset;
        rpmItem.callback = onChoiceWeaponRpm;
        rpmItem.ctx = reinterpret_cast<void*>(static_cast<intptr_t>(i));
        g_weapons[i].rpmMenuItem = menuItemAdd(g_menuPage, &rpmItem);
    }

    VhMenuItem aimToggleItem{};
    aimToggleItem.size = sizeof(VhMenuItem);
    aimToggleItem.kind = VH_ITEM_TOGGLE;
    aimToggleItem.label = "Aim + L3 / Key Toggle";
    aimToggleItem.value = g_aimToggleEnabled ? 1 : 0;
    aimToggleItem.callback = onToggleAimShortcut;
    g_itemAimToggle = menuItemAdd(g_menuPage, &aimToggleItem);

    VhMenuItem pcKeyItem{};
    pcKeyItem.size = sizeof(VhMenuItem);
    pcKeyItem.kind = VH_ITEM_CHOICE;
    pcKeyItem.label = "PC Toggle Key";
    pcKeyItem.options = "B\nV\nC\nMouse4 (X1)\nMouse5 (X2)\nMiddle Mouse\nLeft Ctrl\nOff";
    pcKeyItem.value = g_pcKeyPreset;
    pcKeyItem.callback = onChoicePcKey;
    g_itemPcKey = menuItemAdd(g_menuPage, &pcKeyItem);

    VhMenuItem pcAimItem{};
    pcAimItem.size = sizeof(VhMenuItem);
    pcAimItem.kind = VH_ITEM_TOGGLE;
    pcAimItem.label = "PC Require Aim (RMB)";
    pcAimItem.value = g_pcRequireAim ? 1 : 0;
    pcAimItem.callback = onTogglePcRequireAim;
    g_itemPcRequireAim = menuItemAdd(g_menuPage, &pcAimItem);

    VhMenuItem notifyStyleItem{};
    notifyStyleItem.size = sizeof(VhMenuItem);
    notifyStyleItem.kind = VH_ITEM_CHOICE;
    notifyStyleItem.label = "Notification Style";
    notifyStyleItem.options = "Corner Toast\nGame HUD Toast\nHUD Banner\nBanner + Toast";
    notifyStyleItem.value = g_notifyStyle;
    notifyStyleItem.callback = onChoiceNotifyStyle;
    g_itemNotifyStyle = menuItemAdd(g_menuPage, &notifyStyleItem);

    VhMenuItem reqTargetItem{};
    reqTargetItem.size = sizeof(VhMenuItem);
    reqTargetItem.kind = VH_ITEM_TOGGLE;
    reqTargetItem.label = "Only Holding Burst Gun";
    reqTargetItem.value = g_requireTargetHeld ? 1 : 0;
    reqTargetItem.callback = onToggleRequireTarget;
    g_itemRequireTarget = menuItemAdd(g_menuPage, &reqTargetItem);

    VhMenuItem inspectItem{};
    inspectItem.size = sizeof(VhMenuItem);
    inspectItem.kind = VH_ITEM_ACTION;
    inspectItem.label = "Inspect Held Weapon (Log)";
    inspectItem.callback = onInspectHeldWeapon;
    menuItemAdd(g_menuPage, &inspectItem);

    VhMenuItem infoCtrl{};
    infoCtrl.size = sizeof(VhMenuItem);
    infoCtrl.kind = VH_ITEM_INFO;
    infoCtrl.label = "Pad: LT/L2+L3 | PC: RMB+B (L3+R3=DeadEye)";
    menuItemAdd(g_menuPage, &infoCtrl);
}

void preventLogfTailCall() {
    g_hookTailGuard = g_hookTailGuard + 1u;
}

void __fastcall hookWeaponFireBurst(void* weapon, void* fireCtx) {
    if (weapon) {
        void* liveSpec = nullptr;
        uint32_t liveHash = 0;
        if (memRead(reinterpret_cast<const uint8_t*>(weapon) + 0x28, &liveSpec, sizeof(liveSpec)) &&
            liveSpec &&
            memRead(reinterpret_cast<const uint8_t*>(liveSpec) + kOffsetNameHash, &liveHash, sizeof(liveHash))) {
            const int idx = findWeaponIndexByHash(liveHash);
            if (idx >= 0) {
                const WeaponConfig& cfg = kWeaponConfigs[idx];
                const WeaponRuntimeState& st = g_weapons[idx];

                if (liveSpec != st.spec.objPtr) {
                    StructBlockState liveBlock{};
                    if (readStructBlock(liveSpec, cfg.vanillaAuto, liveBlock, true)) {
                        applyStructBlockMode(cfg, st, liveBlock, true, st.mode, false, "live-spec");
                    }
                }
                if (st.mode == MODE_FULL_AUTO || idx == WEP_ES18) {
                    uint32_t zero = 0u;
                    memWrite(reinterpret_cast<uint8_t*>(weapon) + 0x73C, &zero, sizeof(zero));
                }
                if (!g_loggedFireShot[idx]) {
                    g_loggedFireShot[idx] = true;
                    uintptr_t dataPtr = 0;
                    void* parentPtr = nullptr;
                    uint32_t specBurst = 0, effBurst = 0, c11C8 = 0;
                    float spec44 = 0.0f, c11AC = 0.0f, c11A8 = 0.0f;
                    uint8_t b74 = 0, b78 = 0, b79 = 0;
                    const auto* sp = reinterpret_cast<const uint8_t*>(liveSpec);
                    memRead(sp + kOffsetDataPtr, &dataPtr, sizeof(dataPtr));
                    memRead(sp + kOffsetParentInfoPtr, &parentPtr, sizeof(parentPtr));
                    if (dataPtr >= 0x10000) {
                        memRead(reinterpret_cast<const void*>(dataPtr + kOffsetDataBurstCount), &specBurst, sizeof(specBurst));
                        memRead(reinterpret_cast<const void*>(dataPtr + kOffsetDataBurstDelay), &spec44, sizeof(spec44));
                    }
                    memRead(sp + kOffsetFlagsByte0, &b74, 1);
                    memRead(sp + kOffsetFlagsByte4, &b78, 1);
                    memRead(sp + kOffsetFlagsByte5, &b79, 1);
                    memRead(reinterpret_cast<const uint8_t*>(weapon) + 0x11C8, &c11C8, 4);
                    memRead(reinterpret_cast<const uint8_t*>(weapon) + 0x11AC, &c11AC, 4);
                    memRead(reinterpret_cast<const uint8_t*>(weapon) + 0x11A8, &c11A8, 4);
                    if (g_fnGetEffectiveBurst) {
                        effBurst = g_fnGetEffectiveBurst(specBurst, parentPtr);
                    }
                    logf("[BurstFullAuto] FireShot %s: cweapon=%p specBurst=%u effBurst=%u spec44=%.3f flags=(%02X/%02X/%02X) c11AC=%.4f c11A8=%.3f c11C8=0x%08X",
                         cfg.name, weapon, specBurst, effBurst, spec44, b74, b78, b79, c11AC, c11A8, c11C8);
                }
            }
        }
    }
    if (g_origWeaponFireBurst) {
        g_origWeaponFireBurst(weapon, fireCtx);
    }
    preventLogfTailCall();
}

void* __fastcall hookResolveTimingEntry(void* cg, void* node, void* timingValue) {
    void* orig = g_origResolveTimingEntry ? g_origResolveTimingEntry(cg, node, timingValue) : nullptr;
    if (!orig || !cg || !node || !g_fnCWeaponPoolLookup) {
        return orig;
    }

    const float customDelay = desiredCustomDelaySec(WEP_ES18);
    if (customDelay < 0.01f) {
        return orig;
    }

    uint32_t edgeKey = 0;
    if (!memRead(node, &edgeKey, sizeof(edgeKey)) || edgeKey != kTimingKeyShotDelay) {
        return orig;
    }

    uint32_t wepHandle = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(cg) + 4, &wepHandle, sizeof(wepHandle))) {
        return orig;
    }
    void* cweapon = g_fnCWeaponPoolLookup(wepHandle);
    if (!cweapon) {
        return orig;
    }

    void* liveSpec = nullptr;
    uint32_t liveHash = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x28, &liveSpec, sizeof(liveSpec)) ||
        !liveSpec ||
        !memRead(reinterpret_cast<const uint8_t*>(liveSpec) + kOffsetNameHash, &liveHash, sizeof(liveHash)) ||
        liveHash != kHashSpecEs18) {
        return orig;
    }

    TimingEntryRaw copy{};
    if (!memRead(orig, &copy, sizeof(copy))) {
        return orig;
    }

    bool shouldLog = false;
    const float origDelayForLog = copy.delaySec;
    const uint32_t entryHashForLog = copy.hash;

    AcquireSRWLockExclusive(&g_es18TimingLock);
    if (!g_es18TimingEntry) {
        g_es18TimingEntry = reinterpret_cast<TimingEntryRaw*>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(TimingEntryRaw)));
    }
    TimingEntryRaw* outEntry = g_es18TimingEntry;
    if (outEntry) {
        if (g_es18TimingOrigPtr != orig) {
            copy.delaySec = customDelay;
            *outEntry = copy;
            g_es18TimingOrigPtr = orig;
        } else if (std::fabs(outEntry->delaySec - customDelay) >= 0.0001f) {
            outEntry->delaySec = customDelay;
        }
        if (std::fabs(g_lastLoggedEs18Delay - customDelay) >= 0.0001f) {
            g_lastLoggedEs18Delay = customDelay;
            shouldLog = true;
        }
    }
    ReleaseSRWLockExclusive(&g_es18TimingLock);

    if (shouldLog) {
        logf("[BurstFullAuto] Girardi ES18 timing override (%p, 0x%08X): %.4fs -> %.4fs (~%d RPM)",
             orig, entryHashForLog, origDelayForLog, customDelay,
             static_cast<int>(60.0f / customDelay + 0.5f));
    }
    preventLogfTailCall();
    return outEntry ? outEntry : orig;
}

uint8_t __fastcall hookControlGraphCond(void* ctx, void* fromNode, void* toNode) {
    if (ctx && g_fnCWeaponPoolLookup) {
        uint32_t wepHandle = 0;
        if (memRead(reinterpret_cast<const uint8_t*>(ctx) + 0x10, &wepHandle, sizeof(wepHandle))) {
            void* cweapon = g_fnCWeaponPoolLookup(wepHandle);
            void* liveSpec = nullptr;
            uint32_t liveHash = 0;
            if (cweapon &&
                memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x28, &liveSpec, sizeof(liveSpec)) &&
                liveSpec &&
                memRead(reinterpret_cast<const uint8_t*>(liveSpec) + kOffsetNameHash, &liveHash, sizeof(liveHash))) {
                const int idx = findWeaponIndexByHash(liveHash);
                if (idx >= 0 && g_weapons[idx].mode == MODE_FULL_AUTO) {
                    uint32_t sTo = 0;
                    uint8_t f2F = 0;
                    if (toNode) memRead(reinterpret_cast<const uint8_t*>(toNode) + 4, &sTo, 4);
                    if (sTo == 7u) {
                        memRead(reinterpret_cast<const uint8_t*>(ctx) + 0x2F, &f2F, 1);
                        if (f2F == 0) {
                            return 0;
                        }
                        uint32_t zero = 0u;
                        memWrite(reinterpret_cast<uint8_t*>(ctx) + 0x40, &zero, sizeof(zero));
                    }
                }
            }
        }
    }
    return g_origControlGraphCond ? g_origControlGraphCond(ctx, fromNode, toNode) : 0;
}

void __fastcall hookCWeaponSetup(void* cweapon) {
    int setupIdx = -1;
    uint32_t specHash = 0;
    if (cweapon) {
        void* spec = nullptr;
        if (memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x28, &spec, sizeof(spec)) && spec &&
            memRead(reinterpret_cast<const uint8_t*>(spec) + kOffsetNameHash, &specHash, sizeof(specHash))) {
            if (specHash == kHashSpecEs18) {
                setupIdx = WEP_ES18;
                applyWeaponMode(WEP_ES18, WEP_ES18, false);
            } else if (specHash == kHashSpecEs9) {
                applyWeaponMode(WEP_ES18, -1, false);
            }
        }
    }
    if (g_origCWeaponSetup) {
        g_origCWeaponSetup(cweapon);
    }
    if (setupIdx == WEP_ES18 && cweapon && !g_loggedEs18Setup) {
        g_loggedEs18Setup = true;
        float c11AC = 0.0f, c11A8 = 0.0f;
        uint32_t c11C8 = 0;
        void* cg780 = nullptr;
        memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x11AC, &c11AC, 4);
        memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x11A8, &c11A8, 4);
        memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x11C8, &c11C8, 4);
        memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x780, &cg780, sizeof(cg780));
        logf("[BurstFullAuto] CWeaponSetup ES18: cweapon=%p cg780=%p c11AC=%.4f c11A8=%.3f c11C8=0x%08X",
             cweapon, cg780, c11AC, c11A8, c11C8);
    }
    preventLogfTailCall();
}

void __fastcall hookBuildShotEventFlags(void* shotEvent, void* cweapon, void* weaponInfo) {
    if (g_origBuildShotEventFlags) {
        g_origBuildShotEventFlags(shotEvent, cweapon, weaponInfo);
    }
    if (shotEvent && g_weapons[WEP_ES18].mode == MODE_FULL_AUTO) {
        uint32_t specHash = 0;
        void* liveSpec = nullptr;
        if (cweapon &&
            memRead(reinterpret_cast<const uint8_t*>(cweapon) + 0x28, &liveSpec, sizeof(liveSpec)) &&
            liveSpec) {
            memRead(reinterpret_cast<const uint8_t*>(liveSpec) + kOffsetNameHash, &specHash, sizeof(specHash));
        } else if (weaponInfo) {
            memRead(reinterpret_cast<const uint8_t*>(weaponInfo) + kOffsetNameHash, &specHash, sizeof(specHash));
        }
        if (specHash == kHashSpecEs18) {
            // ES18's WeaponAudioSettings only populates +0x9C (ShotBurst SoundSet) and has -1 at +0x10.
            // Set bit 15 (0x8000) + 0x14 and clear loop conflict bits (0x4020) so ResolveShotEventSoundRefs
            // uses +0x9C (or suppressor SoundSets if attached) and routes cleanly through OneShot.
            uint32_t flagsA0 = 0;
            if (memRead(reinterpret_cast<const uint8_t*>(shotEvent) + 0xA0, &flagsA0, sizeof(flagsA0))) {
                const uint32_t fixedFlags = (flagsA0 & ~0x4020u) | 0x8014u;
                if (fixedFlags != flagsA0) {
                    memWrite(reinterpret_cast<uint8_t*>(shotEvent) + 0xA0, &fixedFlags, sizeof(fixedFlags));
                }
            }
        }
    }
    preventLogfTailCall();
}

void installFireBurstHook() {
    if (g_fireBurstHookId != 0) return;
    uint8_t* base = reinterpret_cast<uint8_t*>(getGameBase());
    if (!base) return;
    g_fnGetEffectiveBurst = reinterpret_cast<FnGetEffectiveBurst>(base + kRvaGetEffectiveBurst);
    g_fnCWeaponPoolLookup = reinterpret_cast<FnCWeaponPoolLookup>(base + kRvaCWeaponPoolLookup);
    static const uint8_t kExpectedPrologue[12] = {
        0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x18, 0x01, 0x00, 0x00
    };
    void* orig = nullptr;
    const int id = hookInstall(g_module, base + kRvaWeaponFireBurst,
                               reinterpret_cast<void*>(&hookWeaponFireBurst), &orig,
                               kExpectedPrologue, sizeof(kExpectedPrologue));
    if (id > 0 && orig) {
        g_fireBurstHookId = id;
        g_origWeaponFireBurst = reinterpret_cast<FnWeaponFireBurst>(orig);
        logf("[BurstFullAuto] Installed WeaponFireBurst hook id=%d at %p", id, base + kRvaWeaponFireBurst);
    } else {
        logf("[BurstFullAuto] WeaponFireBurst hook skipped (id=%d at %p)", id, base + kRvaWeaponFireBurst);
    }

    static const uint8_t kExpectedCgPrologue[16] = {
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
        0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x38
    };
    void* origCg = nullptr;
    const int cgId = hookInstall(g_module, base + kRvaControlGraphCond,
                                 reinterpret_cast<void*>(&hookControlGraphCond), &origCg,
                                 kExpectedCgPrologue, sizeof(kExpectedCgPrologue));
    if (cgId > 0 && origCg) {
        g_cgCondHookId = cgId;
        g_origControlGraphCond = reinterpret_cast<FnControlGraphCond>(origCg);
        logf("[BurstFullAuto] Installed CGCond hook id=%d at %p", cgId, base + kRvaControlGraphCond);
    } else {
        logf("[BurstFullAuto] CGCond hook skipped (id=%d at %p)", cgId, base + kRvaControlGraphCond);
    }

    static const uint8_t kExpectedSetupPrologue[12] = {
        0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x48, 0x8B, 0x49, 0x28
    };
    void* origSetup = nullptr;
    const int setupId = hookInstall(g_module, base + kRvaCWeaponSetup,
                                    reinterpret_cast<void*>(&hookCWeaponSetup), &origSetup,
                                    kExpectedSetupPrologue, sizeof(kExpectedSetupPrologue));
    if (setupId > 0 && origSetup) {
        g_cwSetupHookId = setupId;
        g_origCWeaponSetup = reinterpret_cast<FnCWeaponSetup>(origSetup);
        logf("[BurstFullAuto] Installed CWeaponSetup hook id=%d at %p", setupId, base + kRvaCWeaponSetup);
    } else {
        logf("[BurstFullAuto] CWeaponSetup hook skipped (id=%d at %p)", setupId, base + kRvaCWeaponSetup);
    }

    static const uint8_t kExpectedBuildFlagsPrologue[16] = {
        0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83,
        0xEC, 0x50, 0x48, 0x89, 0xD7, 0x48, 0x89, 0xCE
    };
    void* origBuild = nullptr;
    const int buildId = hookInstall(g_module, base + kRvaBuildShotEventFlags,
                                    reinterpret_cast<void*>(&hookBuildShotEventFlags), &origBuild,
                                    kExpectedBuildFlagsPrologue, sizeof(kExpectedBuildFlagsPrologue));
    if (buildId > 0 && origBuild) {
        g_buildFlagsHookId = buildId;
        g_origBuildShotEventFlags = reinterpret_cast<FnBuildShotEventFlags>(origBuild);
        logf("[BurstFullAuto] Installed BuildShotEventFlags hook id=%d at %p", buildId, base + kRvaBuildShotEventFlags);
    } else {
        logf("[BurstFullAuto] BuildShotEventFlags hook skipped (id=%d at %p)", buildId, base + kRvaBuildShotEventFlags);
    }

    static const uint8_t kExpectedResolveTimingPrologue[19] = {
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
        0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x38, 0x01, 0x00, 0x00
    };
    void* origResolveTiming = nullptr;
    const int resolveTimingId = hookInstall(g_module, base + kRvaResolveTimingEntry,
                                          reinterpret_cast<void*>(&hookResolveTimingEntry),
                                          &origResolveTiming,
                                          kExpectedResolveTimingPrologue,
                                          sizeof(kExpectedResolveTimingPrologue));
    if (resolveTimingId > 0 && origResolveTiming) {
        g_resolveTimingHookId = resolveTimingId;
        g_origResolveTimingEntry = reinterpret_cast<FnResolveTimingEntry>(origResolveTiming);
        logf("[BurstFullAuto] Installed ResolveTimingEntry hook id=%d at %p",
             resolveTimingId, base + kRvaResolveTimingEntry);
    } else {
        logf("[BurstFullAuto] ResolveTimingEntry hook skipped (id=%d at %p)",
             resolveTimingId, base + kRvaResolveTimingEntry);
    }
}

void restoreBlock(const StructBlockState& block) {
    if (!block.valid || !block.objPtr || !block.burstAddr || !block.flagsBaseAddr) return;
    auto* pFlags = reinterpret_cast<uint8_t*>(block.flagsBaseAddr);
    memWrite(reinterpret_cast<void*>(block.burstAddr), &block.origBurst, sizeof(block.origBurst));
    if (block.burstDelayAddr) {
        memWrite(reinterpret_cast<void*>(block.burstDelayAddr), &block.origBurstDelay, sizeof(block.origBurstDelay));
    }
    memWrite(pFlags + 0, &block.origB0, 1);
    memWrite(pFlags + 4, &block.origB4, 1);
    memWrite(pFlags + 5, &block.origB5, 1);
}

void onUnload() {
    if (g_resolveTimingHookId > 0) {
        hookRemove(g_resolveTimingHookId);
        g_resolveTimingHookId = 0;
        g_origResolveTimingEntry = nullptr;
    }
    if (g_buildFlagsHookId > 0) {
        hookRemove(g_buildFlagsHookId);
        g_buildFlagsHookId = 0;
        g_origBuildShotEventFlags = nullptr;
    }
    if (g_cwSetupHookId > 0) {
        hookRemove(g_cwSetupHookId);
        g_cwSetupHookId = 0;
        g_origCWeaponSetup = nullptr;
    }
    if (g_cgCondHookId > 0) {
        hookRemove(g_cgCondHookId);
        g_cgCondHookId = 0;
        g_origControlGraphCond = nullptr;
    }
    if (g_fireBurstHookId > 0) {
        hookRemove(g_fireBurstHookId);
        g_fireBurstHookId = 0;
        g_origWeaponFireBurst = nullptr;
    }
    if (g_inputClaimId > 0 && g_fnInputRelease) {
        g_fnInputRelease(g_inputClaimId);
        g_inputClaimId = 0;
    }
    if (g_fnHudNoticeClear && g_lastHudNoticeId > 0) {
        g_fnHudNoticeClear(VH_NOTICE_TOAST, g_lastHudNoticeId);
        g_lastHudNoticeId = 0;
    }
    for (int i = 0; i < kWeaponCount; ++i) {
        if (g_weapons[i].resolved) {
            restoreBlock(g_weapons[i].spec);
            if (g_weapons[i].parent.valid) {
                restoreBlock(g_weapons[i].parent);
            }
        }
        if (g_weapons[i].timing.valid && g_weapons[i].timing.delayAddr) {
            memWrite(g_weapons[i].timing.delayAddr, &g_weapons[i].timing.origDelaySec, sizeof(float));
        }
    }
    logf("[BurstFullAuto] Restored original burst counts, flags & timings on unload.");
}

void scriptMain() {
    initIniPath();
    loadIni();
    resolveOptionalViceHookApis();
    installFireBurstHook();
    setupMenu();
    refreshInputClaim();

    logf("[BurstFullAuto] Script started (Heathen=%d DSG=%d ES18=%d pcKey=%d notify=%d)",
         g_weapons[WEP_HEATHEN].mode, g_weapons[WEP_DSG].mode, g_weapons[WEP_ES18].mode,
         activePcToggleVk(), g_notifyStyle);

    ULONGLONG lastApplyMs = 0;
    int lastHeldIdx = -2;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const bool ready = isGameplayInputReady();
        const Ped me = ready ? PLAYER::PLAYER_PED_ID() : Ped{};
        const int heldIdx = (ready && me.valid()) ? getHeldTargetWeaponIndex(me) : -1;

        if (lastApplyMs == 0 || (now - lastApplyMs) >= 500u || heldIdx != lastHeldIdx) {
            applyAll(heldIdx, lastApplyMs == 0);
            lastApplyMs = now;
            lastHeldIdx = heldIdx;
        }
        pollTick(heldIdx, ready, me);
        WAIT(0);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        g_module = module;
        scriptRegister(module, scriptMain);
        keyboardHandlerRegister(onKeyEvent);
        unloadHandlerRegister(module, onUnload);
    } else if (reason == DLL_PROCESS_DETACH) {
        keyboardHandlerUnregister(onKeyEvent);
        scriptUnregister(module);
    }
    return TRUE;
}
