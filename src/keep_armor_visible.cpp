#include "gta6_hook.hpp"
#include <intrin.h>
#include <atomic>
#include <cstdio>

namespace {

// Verified RVAs in game_scarlett_master.exe (GTA VI Build 1.0.2.1 · VODKA / VISE)
constexpr uintptr_t kRvaRemoveOutfitTag        = 0x02F7BDC0; // void(void* ped, u32 tagHash)
constexpr uintptr_t kRvaModifyPedOutfit        = 0x02F7BE60; // u8(u32 pedId, u8 isAdd, u32 itemHash, u32 varHash, u32 tagRemove)
constexpr uintptr_t kRvaRefreshPedOutfit       = 0x02F7BF20; // void(u32 pedId)
constexpr uintptr_t kRvaRemoveCollItemsWithTag = 0x027A4A80; // u8(u32 collHandle, u32 tagHash, u32 flags)
constexpr uintptr_t kRvaRemovePedTagByPtr      = 0x027AB680; // void(void* ped, u32 tagHash, void* a3, u32 a4)
constexpr uintptr_t kRvaRemovePedTagById       = 0x027AB790; // void(u32 pedId, u32 tagHash)
constexpr uintptr_t kRvaRemoveCollTaggedItems  = 0x01AD8AB0; // u8(u32 collHandle, u32 tagHash, void* outRemoved)
constexpr uintptr_t kRvaGetPedOutfit           = 0x050A16E0; // uint8_t*(u32 pedId)
constexpr uintptr_t kRvaGetOutfitItemByTag     = 0x027A9410; // void(void* outfitC8, u32 tagHash, OutfitItemSnap* out)
constexpr uintptr_t kRvaIsLocalPlayer          = 0x04E238F0; // u8(u32 pedId)
constexpr uintptr_t kRvaGetPedState            = 0x04E23950; // u8(u32 pedId)
constexpr uintptr_t kRvaRefreshPedArmor        = 0x00C65570; // void(void* ped) — safe, no-op if CHealthComponent is null
constexpr uintptr_t kRvaCheckArmorTag          = 0x00FE1CF0; // u8(void* ped, void* armorDef) — checks outfit tag for armor protection
constexpr uintptr_t kRvaPromptPostUpdate       = 0x006FAB50; // main-thread per-frame tick (unused by YuTV)

constexpr uintptr_t kRvaCallerOnArmorBroken        = 0x04BBD515;
constexpr uintptr_t kRvaCallerVehicleBrokenCleanup = 0x00FE0865;
constexpr uint32_t  kBodyArmorTagHash              = 0xF8BB65BEu;

struct ArmorPreset {
    uint32_t itemHash;
    uint32_t varHash;
};

// Verified official GTA VI store body armor vests for Jason (male) and Lucia (female)
static constexpr ArmorPreset kJasonVests[4] = {
    { 0x63EEBFA8u, 0x44E21C90u },
    { 0xE11D3A03u, 0x44E21C90u },
    { 0xCF6B169Fu, 0x44E21C90u },
    { 0x3CB0712Cu, 0x44E21C90u },
};

static constexpr ArmorPreset kLuciaVests[4] = {
    { 0xAA9DECEFu, 0x44E21C90u },
    { 0x4F08B5C2u, 0x44E21C90u },
    { 0x39FC8BAAu, 0x44E21C90u },
    { 0x5C535057u, 0x44E21C90u },
};

struct OutfitItemSnap {
    uint32_t itemHash = 0; // +0x00
    uint32_t unk04    = 0; // +0x04
    uint32_t varHash  = 0; // +0x08
    uint32_t catHash  = 0; // +0x0C
    uint32_t flags    = 0; // +0x10
};
static_assert(sizeof(OutfitItemSnap) == 20, "OutfitItemSnap must be 20 bytes");

struct CharArmorState {
    bool     wantArmor = false;
    uint32_t itemHash  = 0;
    uint32_t varHash   = 0;
};

struct Config {
    bool enabled = true;
    bool player_only = true;
    bool grant_armor_protection = true;
    bool keep_on_break = true;
    bool keep_after_death = true;
    bool remember_across_sessions = true;
    bool allow_removal_in_cutscenes = false;
    bool debug_log = false;
    int  toggle_vk = 'K';
    int  next_style_vk = 'L';
    int  prev_style_vk = 'J';
};

HMODULE g_self = nullptr;
std::wstring g_dir;
Config g_cfg;
gta6::Logger g_log;
gta6::GameImage g_img;
gta6::HookManager g_hooks;
std::atomic<bool> g_stopping{false};
std::atomic<int> g_logCount{0};
HANDLE g_thread = nullptr;

// Main-thread state (PromptMgr::PostUpdate)
bool g_selfAction = false;
CharArmorState g_charState[2]{}; // [0] = Jason (male), [1] = Lucia (female)
std::atomic<bool> g_cosmeticVest[2] = { false, false }; // true while a mod-equipped vest should grant 0 armor

uint32_t g_lastPedId = 0;
int      g_lastSlot = -1;
uint32_t g_lastWornItem = 0;
uint32_t g_lastWornVar  = 0;
uint64_t g_pedChangedTick = 0;
uint64_t g_lastScanTick = 0;
uint64_t g_actionCooldownUntil = 0;
uint64_t g_lastRestoreTryTick = 0;
int      g_restoreRetries = 0;
bool     g_prevToggleDown = false;
bool     g_prevNextDown   = false;
bool     g_prevPrevDown   = false;

using RemoveOutfitTagFn        = void(*)(void* ped, uint32_t tagHash);
using RemoveCollItemsWithTagFn = uint8_t(*)(uint32_t collHandle, uint32_t tagHash, uint32_t flags);
using RemovePedTagByPtrFn      = void(*)(void* ped, uint32_t tagHash, void* a3, uint32_t a4);
using RemovePedTagByIdFn       = void(*)(uint32_t pedId, uint32_t tagHash);
using RemoveCollTaggedItemsFn  = uint8_t(*)(uint32_t collHandle, uint32_t tagHash, void* outRemoved);
using ModifyPedOutfitFn        = uint8_t(*)(uint32_t pedId, uint8_t isAdd, uint32_t itemHash, uint32_t varHash, uint32_t tagRemove);
using CheckArmorTagFn          = uint8_t(*)(void* ped, void* armorDef);
using PromptPostUpdateFn       = void(*)(uint8_t* mgr, float dt);

RemoveOutfitTagFn        g_origRemoveOutfitTag        = nullptr;
RemoveCollItemsWithTagFn g_origRemoveCollItemsWithTag = nullptr;
RemovePedTagByPtrFn      g_origRemovePedTagByPtr      = nullptr;
RemovePedTagByIdFn       g_origRemovePedTagById       = nullptr;
RemoveCollTaggedItemsFn  g_origRemoveCollTaggedItems  = nullptr;
ModifyPedOutfitFn        g_origModifyPedOutfit        = nullptr;
CheckArmorTagFn          g_origCheckArmorTag          = nullptr;
PromptPostUpdateFn       g_origPromptPostUpdate       = nullptr;

// ---------- Leaf SEH Helpers (no C++ destructors inside __try) ----------

uintptr_t CallerRva(void* retAddr) {
    auto a = reinterpret_cast<uintptr_t>(retAddr);
    if (a >= g_img.base && a < g_img.base + g_img.size) {
        return a - g_img.base;
    }
    return a;
}

bool ShouldBlockCutsceneCheck() {
    if (!g_cfg.allow_removal_in_cutscenes) return true;
    return !gta6::IsCutscenePlaying(g_img.base);
}

bool IsGameWindowFocused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) return false;
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, 64);
    if (wcscmp(cls, L"YuTVBrowserWindowClass") == 0) return false;
    return true;
}

// Finds active local player pedPtr, pedId and character slot (0 = Male/Jason, 1 = Female/Lucia)
// using verified engine gender flag: (ped->modelInfo[0x294] & 0x04) != 0 -> Male (0x1427BCD48)
bool FindLocalPlayerPedSafe(void*& outPedPtr, uint32_t& outPedId, int& outSlot) {
    outPedPtr = nullptr;
    outPedId = 0;
    outSlot = -1;
    if (!g_img.base) return false;
    __try {
        const uint8_t* pool = *reinterpret_cast<const uint8_t* const*>(g_img.base + gta6::rva::kPedPoolPtr);
        if (!pool) return false;
        const uint8_t* items  = *reinterpret_cast<const uint8_t* const*>(pool + 0x00);
        uint32_t stride       = *reinterpret_cast<const uint32_t*>(pool + 0x08);
        uint32_t capacity     = *reinterpret_cast<const uint32_t*>(pool + 0x0C);
        const uint32_t* flags = *reinterpret_cast<const uint32_t* const*>(pool + 0x28);
        uint32_t reqMask      = *reinterpret_cast<const uint32_t*>(pool + 0x30);
        if (!items || !flags || stride == 0 || capacity == 0 || capacity > 8192) return false;

        auto fnIsLocal   = reinterpret_cast<uint8_t(*)(uint32_t)>(g_img.base + kRvaIsLocalPlayer);
        auto fnIsPlayer  = reinterpret_cast<uint8_t(*)(uint32_t)>(g_img.base + gta6::rva::kIsPlayerById);
        auto fnGetOutfit = reinterpret_cast<uint8_t*(*)(uint32_t)>(g_img.base + kRvaGetPedOutfit);

        void*    fallbackPedPtr = nullptr;
        uint32_t fallbackPedId  = 0;
        int      fallbackSlot   = -1;

        for (uint32_t idx = 0; idx < capacity; ++idx) {
            uint32_t f = flags[idx];
            if (((~f) & reqMask) != 0) continue;
            uint8_t* ped = const_cast<uint8_t*>(items + static_cast<size_t>(idx) * static_cast<size_t>(stride));
            uint32_t pedId = *reinterpret_cast<const uint32_t*>(ped + 0x9C);
            if (pedId == 0 || (pedId & 0x1FFFFu) == 0x1FFFFu) continue;
            if (!fnIsPlayer(pedId)) continue;
            if (!fnGetOutfit(pedId)) continue;

            const uint8_t* modelInfo = *reinterpret_cast<const uint8_t* const*>(ped + 0x20);
            if (!modelInfo) continue;
            bool isMale = (modelInfo[0x294] & 0x04u) != 0;
            int slot = isMale ? 0 : 1;

            if (fnIsLocal(pedId)) {
                outPedPtr = ped;
                outPedId = pedId;
                outSlot = slot;
                return true;
            }
            if (fallbackPedId == 0) {
                fallbackPedPtr = ped;
                fallbackPedId = pedId;
                fallbackSlot = slot;
            }
        }
        if (fallbackPedId != 0) {
            outPedPtr = fallbackPedPtr;
            outPedId = fallbackPedId;
            outSlot = fallbackSlot;
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

int GetPedCharSlotSafe(void* pedPtr) {
    if (!pedPtr) return -1;
    __try {
        const uint8_t* ped = reinterpret_cast<const uint8_t*>(pedPtr);
        const uint8_t* modelInfo = *reinterpret_cast<const uint8_t* const*>(ped + 0x20);
        if (!modelInfo) return -1;
        return (modelInfo[0x294] & 0x04u) != 0 ? 0 : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool IsBodyArmorDefSafe(void* armorDef) {
    if (!armorDef) return false;
    __try {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(armorDef);
        uint32_t slotIdx = *reinterpret_cast<const uint32_t*>(p + 0x00);
        uint32_t tagHash = *reinterpret_cast<const uint32_t*>(p + 0x10);
        return (slotIdx == 1u) || (tagHash == kBodyArmorTagHash);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int FindVestOwnerSlot(uint32_t itemHash) {
    if (itemHash == 0) return -1;
    for (int i = 0; i < 4; ++i) {
        if (kJasonVests[i].itemHash == itemHash) return 0;
        if (kLuciaVests[i].itemHash == itemHash) return 1;
    }
    return -1;
}

void CallRefreshPedArmorSafe(void* pedPtr) {
    if (!g_img.base || !pedPtr) return;
    __try {
        auto fn = reinterpret_cast<void(*)(void*)>(g_img.base + kRvaRefreshPedArmor);
        fn(pedPtr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

bool QueryWornBodyArmorSafe(uint32_t pedId, OutfitItemSnap& outSnap) {
    outSnap = {};
    if (!g_img.base || pedId == 0) return false;
    __try {
        auto fnGetOutfit = reinterpret_cast<uint8_t*(*)(uint32_t)>(g_img.base + kRvaGetPedOutfit);
        auto fnGetByTag  = reinterpret_cast<void(*)(void*, uint32_t, OutfitItemSnap*)>(g_img.base + kRvaGetOutfitItemByTag);
        uint8_t* outfit = fnGetOutfit(pedId);
        if (!outfit) return false;
        fnGetByTag(outfit + 0xC8, kBodyArmorTagHash, &outSnap);
        return outSnap.itemHash != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outSnap = {};
        return false;
    }
}

uint8_t QueryPedStateSafe(uint32_t pedId) {
    if (!g_img.base || pedId == 0) return 0;
    __try {
        auto fn = reinterpret_cast<uint8_t(*)(uint32_t)>(g_img.base + kRvaGetPedState);
        return fn(pedId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uint8_t CallModifyPedOutfitSafe(uint32_t pedId, uint8_t isAdd, uint32_t itemHash, uint32_t varHash, uint32_t tagRemove) {
    if (!g_img.base || pedId == 0) return 0;
    __try {
        auto fn = g_origModifyPedOutfit
            ? g_origModifyPedOutfit
            : reinterpret_cast<ModifyPedOutfitFn>(g_img.base + kRvaModifyPedOutfit);
        return fn(pedId, isAdd, itemHash, varHash, tagRemove);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void CallRefreshPedOutfitSafe(uint32_t pedId) {
    if (!g_img.base || pedId == 0) return;
    __try {
        auto fn = reinterpret_cast<void(*)(uint32_t)>(g_img.base + kRvaRefreshPedOutfit);
        fn(pedId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---------- State Persistence (per-character Jason / Lucia) ----------

const ArmorPreset* GetPresetsForSlot(int slot, int& outCount) {
    outCount = 4;
    return (slot == 1) ? kLuciaVests : kJasonVests;
}

std::wstring StateFilePath() {
    return g_dir + L"\\keep_armor_visible_state.ini";
}

void SaveCharStates() {
    if (!g_cfg.remember_across_sessions) return;
    std::ofstream f(StateFilePath());
    if (!f.is_open()) return;
    char buf[256];
    for (int i = 0; i < 2; ++i) {
        const char* pfx = (i == 0) ? "jason" : "lucia";
        snprintf(buf, sizeof(buf),
            "%s_want=%d\n%s_item=0x%08X\n%s_var=0x%08X\n",
            pfx, g_charState[i].wantArmor ? 1 : 0,
            pfx, g_charState[i].itemHash,
            pfx, g_charState[i].varHash);
        f << buf;
    }
}

void LoadCharStates() {
    // Initialize defaults to official store vest #1 for each character (not worn until toggled/equipped)
    g_charState[0] = { false, kJasonVests[0].itemHash, kJasonVests[0].varHash };
    g_charState[1] = { false, kLuciaVests[0].itemHash, kLuciaVests[0].varHash };

    if (!g_cfg.remember_across_sessions) return;
    gta6::SimpleToml st;
    if (!st.Load(StateFilePath())) return;
    for (int i = 0; i < 2; ++i) {
        std::string pfx = (i == 0) ? "jason" : "lucia";
        g_charState[i].wantArmor = st.GetBool((pfx + "_want").c_str(), false);
        std::string ih = st.GetString((pfx + "_item").c_str(), "0");
        std::string vh = st.GetString((pfx + "_var").c_str(), "0");
        uint32_t item = static_cast<uint32_t>(strtoul(ih.c_str(), nullptr, 0));
        uint32_t var  = static_cast<uint32_t>(strtoul(vh.c_str(), nullptr, 0));
        if (item != 0) {
            g_charState[i].itemHash = item;
            g_charState[i].varHash  = var ? var : 0x44E21C90u;
        }
    }
}

// ---------- Equip / Remove / Cycle (Main Thread Only) ----------

bool EquipVestNow(void* pedPtr, uint32_t pedId, int slot, uint32_t itemHash, uint32_t varHash, uint64_t now) {
    if (pedId == 0 || itemHash == 0) return false;
    if (slot == 0 || slot == 1) {
        g_cosmeticVest[slot].store(!g_cfg.grant_armor_protection, std::memory_order_release);
    }

    g_selfAction = true;
    CallModifyPedOutfitSafe(pedId, 0, 0, 0, kBodyArmorTagHash);
    uint8_t added = CallModifyPedOutfitSafe(pedId, 1, itemHash, varHash, 0);
    CallRefreshPedOutfitSafe(pedId);
    g_selfAction = false;

    if (!g_cfg.grant_armor_protection && pedPtr) {
        // Re-evaluate armor slots cleanly (never allocates CHealthComponent)
        CallRefreshPedArmorSafe(pedPtr);
    }

    g_lastWornItem = itemHash;
    g_lastWornVar  = varHash;
    g_actionCooldownUntil = now + 1000;
    if (g_cfg.debug_log) {
        g_log.Printf("EquipVest pedId=0x%X item=0x%08X var=0x%08X -> added=%u (grantArmor=%d)",
            pedId, itemHash, varHash, static_cast<unsigned>(added), g_cfg.grant_armor_protection ? 1 : 0);
    }
    return added != 0;
}

void RemoveVestNow(uint32_t pedId, uint64_t now) {
    if (pedId == 0) return;
    g_selfAction = true;
    CallModifyPedOutfitSafe(pedId, 0, 0, 0, kBodyArmorTagHash);
    CallRefreshPedOutfitSafe(pedId);
    g_selfAction = false;

    g_lastWornItem = 0;
    g_lastWornVar  = 0;
    g_actionCooldownUntil = now + 1000;
    if (g_cfg.debug_log) {
        g_log.Printf("RemoveVest pedId=0x%X -> removed", pedId);
    }
}

void HandleToggleVest(void* pedPtr, uint32_t pedId, int slot, uint64_t now) {
    if (slot != 0 && slot != 1) return;

    OutfitItemSnap cur{};
    bool currentlyWorn = QueryWornBodyArmorSafe(pedId, cur);

    if (currentlyWorn || g_charState[slot].wantArmor) {
        if (currentlyWorn && cur.itemHash != 0) {
            g_charState[slot].itemHash = cur.itemHash;
            g_charState[slot].varHash  = cur.varHash;
        }
        g_charState[slot].wantArmor = false;
        g_cosmeticVest[slot].store(false, std::memory_order_release);
        g_restoreRetries = 0;
        RemoveVestNow(pedId, now);
        SaveCharStates();
        if (g_cfg.debug_log) {
            g_log.Printf("Toggle OFF (%s): saved=0x%08X/0x%08X",
                slot == 0 ? "Jason" : "Lucia", g_charState[slot].itemHash, g_charState[slot].varHash);
        }
        return;
    }

    int count = 0;
    const ArmorPreset* presets = GetPresetsForSlot(slot, count);
    uint32_t item = g_charState[slot].itemHash ? g_charState[slot].itemHash : presets[0].itemHash;
    uint32_t var  = g_charState[slot].itemHash ? g_charState[slot].varHash  : presets[0].varHash;

    if (EquipVestNow(pedPtr, pedId, slot, item, var, now)) {
        g_charState[slot].itemHash  = item;
        g_charState[slot].varHash   = var;
        g_charState[slot].wantArmor = true;
        g_restoreRetries = 0;
        SaveCharStates();
        if (g_cfg.debug_log) {
            g_log.Printf("Toggle ON (%s): item=0x%08X/0x%08X",
                slot == 0 ? "Jason" : "Lucia", item, var);
        }
    }
}

void HandleCycleVest(void* pedPtr, uint32_t pedId, int slot, int dir, uint64_t now) {
    if (slot != 0 && slot != 1) return;
    int count = 0;
    const ArmorPreset* presets = GetPresetsForSlot(slot, count);

    uint32_t curItem = g_charState[slot].itemHash;
    int curIdx = -1;
    for (int i = 0; i < count; ++i) {
        if (presets[i].itemHash == curItem) {
            curIdx = i;
            break;
        }
    }

    int nextIdx = (curIdx < 0)
        ? ((dir > 0) ? 0 : (count - 1))
        : ((curIdx + dir) % count + count) % count;

    const auto& p = presets[nextIdx];
    if (EquipVestNow(pedPtr, pedId, slot, p.itemHash, p.varHash, now)) {
        g_charState[slot].itemHash  = p.itemHash;
        g_charState[slot].varHash   = p.varHash;
        g_charState[slot].wantArmor = true;
        g_restoreRetries = 0;
        SaveCharStates();
        if (g_cfg.debug_log) {
            g_log.Printf("Cycle %+d (%s): preset %d/%d item=0x%08X/0x%08X",
                dir, slot == 0 ? "Jason" : "Lucia", nextIdx + 1, count, p.itemHash, p.varHash);
        }
    }
}

void OnMainThreadTick() {
    if (!g_cfg.enabled || g_stopping.load(std::memory_order_relaxed)) return;

    uint64_t now = GetTickCount64();

    bool focused = IsGameWindowFocused();
    bool togglePressed = false;
    bool nextPressed   = false;
    bool prevPressed   = false;

    if (focused) {
        if (g_cfg.toggle_vk != 0) {
            bool down = (GetAsyncKeyState(g_cfg.toggle_vk) & 0x8000) != 0;
            if (down && !g_prevToggleDown) togglePressed = true;
            g_prevToggleDown = down;
        }
        if (g_cfg.next_style_vk != 0) {
            bool down = (GetAsyncKeyState(g_cfg.next_style_vk) & 0x8000) != 0;
            if (down && !g_prevNextDown) nextPressed = true;
            g_prevNextDown = down;
        }
        if (g_cfg.prev_style_vk != 0) {
            bool down = (GetAsyncKeyState(g_cfg.prev_style_vk) & 0x8000) != 0;
            if (down && !g_prevPrevDown) prevPressed = true;
            g_prevPrevDown = down;
        }
    } else {
        g_prevToggleDown = false;
        g_prevNextDown   = false;
        g_prevPrevDown   = false;
    }

    bool anyKey = togglePressed || nextPressed || prevPressed;
    if (!anyKey && (now - g_lastScanTick < 250)) return;
    g_lastScanTick = now;

    void* pedPtr = nullptr;
    uint32_t pedId = 0;
    int slot = -1;
    if (!FindLocalPlayerPedSafe(pedPtr, pedId, slot)) return;
    if (slot != 0 && slot != 1) return;

    if (pedId != g_lastPedId || slot != g_lastSlot) {
        if (g_cfg.debug_log) {
            g_log.Printf("player ped changed: 0x%X(%s) -> 0x%X(%s) state=%u",
                g_lastPedId, g_lastSlot == 0 ? "Jason" : (g_lastSlot == 1 ? "Lucia" : "?"),
                pedId, slot == 0 ? "Jason" : "Lucia",
                static_cast<unsigned>(QueryPedStateSafe(pedId)));
        }
        g_lastPedId = pedId;
        g_lastSlot = slot;
        g_pedChangedTick = now;
        g_restoreRetries = 0;
        g_lastWornItem = 0;
        g_lastWornVar  = 0;
    }

    if (anyKey) {
        if (togglePressed) HandleToggleVest(pedPtr, pedId, slot, now);
        else if (nextPressed) HandleCycleVest(pedPtr, pedId, slot, +1, now);
        else if (prevPressed) HandleCycleVest(pedPtr, pedId, slot, -1, now);
        return;
    }

    if (now < g_actionCooldownUntil) return;

    OutfitItemSnap cur{};
    bool worn = QueryWornBodyArmorSafe(pedId, cur);

    if (worn) {
        g_restoreRetries = 0;
        if (cur.itemHash != g_lastWornItem || cur.varHash != g_lastWornVar) {
            g_lastWornItem = cur.itemHash;
            g_lastWornVar  = cur.varHash;
            if (!g_charState[slot].wantArmor ||
                g_charState[slot].itemHash != cur.itemHash ||
                g_charState[slot].varHash  != cur.varHash) {
                g_charState[slot].wantArmor = true;
                g_charState[slot].itemHash  = cur.itemHash;
                g_charState[slot].varHash   = cur.varHash;
                SaveCharStates();
                if (g_cfg.debug_log) {
                    g_log.Printf("remembered native vest (%s): item=0x%08X var=0x%08X",
                        slot == 0 ? "Jason" : "Lucia", cur.itemHash, cur.varHash);
                }
            }
        }
    } else if (g_cfg.keep_after_death && g_charState[slot].wantArmor && g_charState[slot].itemHash != 0) {
        if (g_cfg.allow_removal_in_cutscenes && gta6::IsCutscenePlaying(g_img.base)) return;
        if (now - g_pedChangedTick < 1500) return;
        if (now - g_lastRestoreTryTick < 1500) return;

        uint8_t pstate = QueryPedStateSafe(pedId);
        if (pstate == 5 || pstate == 6) return;

        g_lastRestoreTryTick = now;
        if (g_restoreRetries < 5) {
            ++g_restoreRetries;
            if (g_cfg.debug_log) {
                g_log.Printf("auto-restoring vest (%s, try #%d): ped=0x%X item=0x%08X var=0x%08X state=%u",
                    slot == 0 ? "Jason" : "Lucia", g_restoreRetries, pedId,
                    g_charState[slot].itemHash, g_charState[slot].varHash,
                    static_cast<unsigned>(pstate));
            }
            EquipVestNow(pedPtr, pedId, slot, g_charState[slot].itemHash, g_charState[slot].varHash, now);
        }
    }
}

// ---------- Hook Detours ----------

void LogEvent(const char* name, uintptr_t retRva, uint64_t subject, uint32_t tagHash, bool isPlayer, bool blocked) {
    if (!g_cfg.debug_log) return;
    if (!isPlayer && g_logCount.load() >= 120) return;
    g_logCount.fetch_add(1);
    g_log.Printf("%s caller=+0x%llX subj=0x%llX tag=0x%08X isPlayer=%d -> %s",
        name,
        static_cast<unsigned long long>(retRva),
        static_cast<unsigned long long>(subject),
        tagHash, isPlayer ? 1 : 0,
        blocked ? "BLOCKED" : "PASS");
}

void DetourRemoveOutfitTag(void* ped, uint32_t tagHash) {
    if (!g_selfAction && g_cfg.enabled && tagHash == kBodyArmorTagHash) {
        uintptr_t retRva = CallerRva(_ReturnAddress());
        bool isBreakStrip = (retRva == kRvaCallerOnArmorBroken ||
                             retRva == kRvaCallerVehicleBrokenCleanup);
        bool wantBlock = (isBreakStrip && g_cfg.keep_on_break) || g_cfg.keep_after_death;
        if (wantBlock) {
            bool isPlayer = gta6::IsPlayerPedPtr(g_img.base, ped);
            bool blocked = (!g_cfg.player_only || isPlayer) && ShouldBlockCutsceneCheck();
            LogEvent("RemoveOutfitTag", retRva, reinterpret_cast<uintptr_t>(ped), tagHash, isPlayer, blocked);
            if (blocked) return;
        }
    }
    g_origRemoveOutfitTag(ped, tagHash);
}

uint8_t DetourRemoveCollItemsWithTag(uint32_t collHandle, uint32_t tagHash, uint32_t flags) {
    if (!g_selfAction && g_cfg.enabled && g_cfg.keep_after_death && tagHash == kBodyArmorTagHash) {
        uintptr_t retRva = CallerRva(_ReturnAddress());
        bool blocked = ShouldBlockCutsceneCheck();
        LogEvent("RemoveCollItemsWithTag", retRva, collHandle, tagHash, true, blocked);
        if (blocked) return 0;
    }
    return g_origRemoveCollItemsWithTag(collHandle, tagHash, flags);
}

void DetourRemovePedTagByPtr(void* ped, uint32_t tagHash, void* a3, uint32_t a4) {
    if (!g_selfAction && g_cfg.enabled && g_cfg.keep_after_death && tagHash == kBodyArmorTagHash) {
        uintptr_t retRva = CallerRva(_ReturnAddress());
        bool isPlayer = gta6::IsPlayerPedPtr(g_img.base, ped);
        bool blocked = (!g_cfg.player_only || isPlayer) && ShouldBlockCutsceneCheck();
        LogEvent("RemovePedTagByPtr", retRva, reinterpret_cast<uintptr_t>(ped), tagHash, isPlayer, blocked);
        if (blocked) return;
    }
    g_origRemovePedTagByPtr(ped, tagHash, a3, a4);
}

void DetourRemovePedTagById(uint32_t pedId, uint32_t tagHash) {
    if (!g_selfAction && g_cfg.enabled && g_cfg.keep_after_death && tagHash == kBodyArmorTagHash) {
        uintptr_t retRva = CallerRva(_ReturnAddress());
        bool isPlayer = gta6::IsPlayerById(g_img.base, pedId);
        bool blocked = (!g_cfg.player_only || isPlayer) && ShouldBlockCutsceneCheck();
        LogEvent("RemovePedTagById", retRva, pedId, tagHash, isPlayer, blocked);
        if (blocked) return;
    }
    g_origRemovePedTagById(pedId, tagHash);
}

uint8_t DetourRemoveCollTaggedItems(uint32_t collHandle, uint32_t tagHash, void* outRemoved) {
    if (!g_selfAction && g_cfg.enabled && g_cfg.keep_after_death && tagHash == kBodyArmorTagHash) {
        uintptr_t retRva = CallerRva(_ReturnAddress());
        bool blocked = ShouldBlockCutsceneCheck();
        LogEvent("RemoveCollTaggedItems", retRva, collHandle, tagHash, true, blocked);
        if (blocked) return 0;
    }
    return g_origRemoveCollTaggedItems(collHandle, tagHash, outRemoved);
}

uint8_t DetourModifyPedOutfit(uint32_t pedId, uint8_t isAdd, uint32_t itemHash, uint32_t varHash, uint32_t tagRemove) {
    if (!g_selfAction && g_cfg.enabled && isAdd != 0 && itemHash != 0) {
        int ownerSlot = FindVestOwnerSlot(itemHash);
        if (ownerSlot >= 0 && gta6::IsPlayerById(g_img.base, pedId)) {
            // Player equipped/bought a real vest in-game -> restore real armor protection
            if (g_cosmeticVest[ownerSlot].exchange(false, std::memory_order_acq_rel) && g_cfg.debug_log) {
                g_log.Printf("Native vest equip detected (slot=%d item=0x%08X) -> cosmetic flag cleared",
                    ownerSlot, itemHash);
            }
        }
    }
    return g_origModifyPedOutfit(pedId, isAdd, itemHash, varHash, tagRemove);
}

uint8_t DetourCheckArmorTag(void* ped, void* armorDef) {
    if (g_cfg.enabled && !g_cfg.grant_armor_protection && ped && armorDef) {
        if (g_cosmeticVest[0].load(std::memory_order_acquire) ||
            g_cosmeticVest[1].load(std::memory_order_acquire)) {
            if (IsBodyArmorDefSafe(armorDef) && gta6::IsPlayerPedPtr(g_img.base, ped)) {
                int slot = GetPedCharSlotSafe(ped);
                if ((slot == 0 || slot == 1) && g_cosmeticVest[slot].load(std::memory_order_acquire)) {
                    return 0;
                }
            }
        }
    }
    return g_origCheckArmorTag(ped, armorDef);
}

void DetourPromptPostUpdate(uint8_t* mgr, float dt) {
    g_origPromptPostUpdate(mgr, dt);
    OnMainThreadTick();
}

void LoadConfig() {
    gta6::SimpleToml toml;
    std::wstring cfgPath = g_dir + L"\\keep_armor_visible.toml";
    if (toml.Load(cfgPath)) {
        g_cfg.enabled                    = toml.GetBool("enabled", true);
        g_cfg.player_only                = toml.GetBool("player_only", true);
        g_cfg.grant_armor_protection     = toml.GetBool("grant_armor_protection", true);
        g_cfg.keep_on_break              = toml.GetBool("keep_on_break", true);
        g_cfg.keep_after_death           = toml.GetBool("keep_after_death", true);
        g_cfg.remember_across_sessions   = toml.GetBool("remember_across_sessions", true);
        g_cfg.allow_removal_in_cutscenes = toml.GetBool("allow_removal_in_cutscenes", false);
        g_cfg.debug_log                  = toml.GetBool("debug_log", false);
        g_cfg.toggle_vk                  = gta6::ParseVirtualKey(toml.GetString("toggle_key", "K"), 'K');
        g_cfg.next_style_vk              = gta6::ParseVirtualKey(toml.GetString("next_style_key", "L"), 'L');
        g_cfg.prev_style_vk              = gta6::ParseVirtualKey(toml.GetString("prev_style_key", "J"), 'J');
    }
    LoadCharStates();
}

DWORD WINAPI InitThread(LPVOID) {
    LoadConfig();
    g_log.Open(g_dir + L"\\keep_armor_visible.log", g_cfg.debug_log);
    g_log.Printf("Keep Body Armor Visible v1.0.1 loaded (enabled=%d, player_only=%d, grant_armor=%d, on_break=%d, after_death=%d, toggle=0x%X, prev=0x%X, next=0x%X)",
        g_cfg.enabled ? 1 : 0,
        g_cfg.player_only ? 1 : 0,
        g_cfg.grant_armor_protection ? 1 : 0,
        g_cfg.keep_on_break ? 1 : 0,
        g_cfg.keep_after_death ? 1 : 0,
        g_cfg.toggle_vk, g_cfg.prev_style_vk, g_cfg.next_style_vk);

    while (!g_stopping.load()) {
        if (gta6::FindGameImage(g_img)) break;
        Sleep(100);
    }
    if (g_stopping.load()) return 0;

    g_log.Printf("Found game image '%s' at 0x%llX (size=0x%X, ts=0x%X)",
        g_img.name, static_cast<unsigned long long>(g_img.base), g_img.size, g_img.timestamp);

    if (!g_hooks.Init(g_img.base, g_img.size)) {
        g_log.Printf("ERROR: HookManager::Init failed");
        return 0;
    }

    static const uint8_t kPrologueF7BDC0[7] = { 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30 };
    static const uint8_t kPrologue7A4A80[7] = { 0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55 };
    static const uint8_t kPrologue7AB680[7] = { 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20 };
    static const uint8_t kPrologue7AB790[7] = { 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20 };
    static const uint8_t kPrologueAD8AB0[6] = { 0x41, 0x57, 0x41, 0x56, 0x41, 0x55 };
    static const uint8_t kPrologueF7BE60[6] = { 0x41, 0x57, 0x41, 0x56, 0x56, 0x57 };
    static const uint8_t kPrologueFE1CF0[6] = { 0x56, 0x57, 0x48, 0x83, 0xEC, 0x28 };
    static const uint8_t kPrologue6FAB50[8] = { 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x38 };

    int ok = 0;
    if (g_hooks.Install(g_img.base + kRvaRemoveOutfitTag, kPrologueF7BDC0, sizeof(kPrologueF7BDC0), sizeof(kPrologueF7BDC0),
            reinterpret_cast<void*>(&DetourRemoveOutfitTag), &g_origRemoveOutfitTag, &g_log, "RemoveOutfitTag")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaRemoveCollItemsWithTag, kPrologue7A4A80, sizeof(kPrologue7A4A80), sizeof(kPrologue7A4A80),
            reinterpret_cast<void*>(&DetourRemoveCollItemsWithTag), &g_origRemoveCollItemsWithTag, &g_log, "RemoveCollItemsWithTag")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaRemovePedTagByPtr, kPrologue7AB680, sizeof(kPrologue7AB680), sizeof(kPrologue7AB680),
            reinterpret_cast<void*>(&DetourRemovePedTagByPtr), &g_origRemovePedTagByPtr, &g_log, "RemovePedTagByPtr")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaRemovePedTagById, kPrologue7AB790, sizeof(kPrologue7AB790), sizeof(kPrologue7AB790),
            reinterpret_cast<void*>(&DetourRemovePedTagById), &g_origRemovePedTagById, &g_log, "RemovePedTagById")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaRemoveCollTaggedItems, kPrologueAD8AB0, sizeof(kPrologueAD8AB0), sizeof(kPrologueAD8AB0),
            reinterpret_cast<void*>(&DetourRemoveCollTaggedItems), &g_origRemoveCollTaggedItems, &g_log, "RemoveCollTaggedItems")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaModifyPedOutfit, kPrologueF7BE60, sizeof(kPrologueF7BE60), sizeof(kPrologueF7BE60),
            reinterpret_cast<void*>(&DetourModifyPedOutfit), &g_origModifyPedOutfit, &g_log, "ModifyPedOutfit")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaCheckArmorTag, kPrologueFE1CF0, sizeof(kPrologueFE1CF0), sizeof(kPrologueFE1CF0),
            reinterpret_cast<void*>(&DetourCheckArmorTag), &g_origCheckArmorTag, &g_log, "CheckArmorTag")) ++ok;
    if (g_hooks.Install(g_img.base + kRvaPromptPostUpdate, kPrologue6FAB50, sizeof(kPrologue6FAB50), sizeof(kPrologue6FAB50),
            reinterpret_cast<void*>(&DetourPromptPostUpdate), &g_origPromptPostUpdate, &g_log, "PromptMgr::PostUpdate")) ++ok;

    g_log.Printf("Wearable Body Armor active (%d/8 hooks installed).", ok);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_self = hModule;
        g_dir = gta6::GetModuleDirectory(hModule);
        g_thread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stopping.store(true);
        if (g_thread) {
            WaitForSingleObject(g_thread, 2000);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        g_hooks.UninstallAll();
        g_log.Close();
    }
    return TRUE;
}
