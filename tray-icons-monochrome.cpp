// ==WindhawkMod==
// @id              tray-icons-monochrome
// @name            Monochrome Tray Icons
// @description     Turns colored system tray icons into white or black icons based on the Windows theme
// @version         1.6.0
// @author          Frixed
// @github          https://github.com/frixed
// @include         explorer.exe
// @compilerOptions -lcomctl32 -lgdi32 -ladvapi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Monochrome Tray Icons

Turns system tray (notification area) icons into monochrome icons: **white**
with the dark theme and **black** with the light theme. When you switch
themes, the icons are regenerated automatically.

## Modes

* **Knockout** (default): the body of the icon (for example, the Steam
  circle) is painted solid and the white or black logo inside it is cut
  out, like official monochrome icons.
* **Silhouette**: every visible pixel becomes pure white/black. Very
  uniform, but icons with a solid background end up as a plain shape.
* **Luminance**: keeps the inner detail of the icon using its brightness.
  The lighter areas of the original stand out more.

With **Per-program mode** you can use a different mode for a specific
program (for example, Silhouette only for one whose icon doesn't look good
with Knockout).

## Notes

* System icons (network, volume, battery) are not changed: they are already
  monochrome and Windows draws them differently.
* Icons that use color to convey information (VPN connected/disconnected,
  Discord status, etc.) lose that information. Add those programs to the
  excluded list, or turn on **Keep colored badges** to leave only the small
  notification dot in color.
* **Keep colored badges** looks for a single small, compact colored spot in a
  corner of the icon, with a different color from the rest. Multicolored logos
  are left alone, so some unusual badges may not be detected.
* When the mod is enabled while Explorer is already running, programs are
  asked to register their icons again (`TaskbarCreated` message). If an icon
  stays in color, restart that program or Explorer.
* When the mod is disabled, the original icons are restored.
* Like the native Windows icons, black icons (light theme) are drawn at about
  89% opacity. Use **Opacity** to make all icons lighter.
* Solid icons cover more area than the thin-line native ones, so they look
  heavier even with the same color. **Balance weight** lightens only those
  icons, and **Balance strength** sets how much.
* **Hidden programs**: the icons of these programs never reach the tray.
  Their balloon notifications aren't shown either, because they go through
  the same icon. If you remove a program from the list, its icon comes back.
  To hide only one of a program's icons, add part of its tooltip text after a
  `|`: `nvcontainer.exe|NVIDIA App`.

[**Donate with PayPal**](https://www.paypal.com/donate?hosted_button_id=W7BHDHGZP6CHY)
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- mode: knockout
  $name: Conversion mode
  $options:
  - knockout: Knockout (silhouette with the logo cut out)
  - silhouette: Silhouette (flat color)
  - luminance: Luminance (keeps detail)
- color: auto
  $name: Color
  $options:
  - auto: Automatic, based on the Windows theme
  - white: Always white
  - black: Always black
- opacity: 100
  $name: Opacity (%)
  $description: >-
    Lower it to make the icons lighter. At 100%, they match the native Windows
    icons (white at full opacity, black at about 89%).
- balanceWeight: true
  $name: Balance weight
  $description: >-
    Lightens solid icons (like the Steam disc) so they don't look heavier
    than the thin-line native Windows icons. They become dark gray instead of
    black.
- balanceStrength: 50
  $name: Balance strength (1-100)
  $description: >-
    How much solid icons are lightened when Balance weight is on. Higher
    values make them grayer.
- keepBadges: false
  $name: Keep colored badges
  $description: >-
    Leaves small notification dots (like the red one of Windows Update or
    Discord) in their original color. The rest of the icon is still
    monochrome.
- programModes:
  - - program: ""
      $name: Program
      $description: Executable name, for example steam.exe
    - mode: silhouette
      $name: Mode
      $options:
      - knockout: Knockout
      - silhouette: Silhouette
      - luminance: Luminance
  $name: Per-program mode
  $description: Use a different conversion mode for the icons of these programs
- exclusions:
  - ""
  $name: Excluded programs
  $description: Executable name whose icons are left in color, for example vpnclient.exe
- hidden:
  - ""
  $name: Hidden programs
  $description: >-
    Executable name whose icon doesn't appear in the tray, for example
    steam.exe. To hide only one of its icons, add part of the icon's tooltip
    after a |, for example nvcontainer.exe|NVIDIA App. The program keeps
    working normally.
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <commctrl.h>
#include <shellapi.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Format of the WM_COPYDATA that Shell_NotifyIcon sends to Shell_TrayWnd.
// It uses a NOTIFYICONDATA with 32-bit handles, the same for 32-bit and
// 64-bit processes.
// ---------------------------------------------------------------------------

struct NOTIFYICONDATA32 {
    DWORD cbSize;
    DWORD hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    union {
        UINT uTimeout;
        UINT uVersion;
    };
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};

struct TRAYNOTIFYDATA {
    DWORD dwSignature;
    DWORD dwMessage;
    NOTIFYICONDATA32 nid;
};

constexpr DWORD kTraySignature = 0x34753423;
constexpr ULONG_PTR kTrayCopyDataId = 1;
constexpr size_t kNidOffset = offsetof(TRAYNOTIFYDATA, nid);
constexpr size_t kMinSize =
    kNidOffset + offsetof(NOTIFYICONDATA32, hIcon) + sizeof(DWORD);
constexpr size_t kStateEnd =
    kNidOffset + offsetof(NOTIFYICONDATA32, dwStateMask) + sizeof(DWORD);
constexpr size_t kGuidEnd =
    kNidOffset + offsetof(NOTIFYICONDATA32, guidItem) + sizeof(GUID);

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------

enum class Mode { Knockout, Silhouette, Luminance };
enum class ColorPref { Auto, White, Black };

struct Settings {
    Mode mode = Mode::Knockout;
    ColorPref color = ColorPref::Auto;
    int opacity = 100;  // Percent.
    bool balanceWeight = true;
    int balanceStrength = 50;  // 1-100.
    bool keepBadges = false;
    std::vector<std::wstring> exclusions;
    std::vector<std::pair<std::wstring, Mode>> programModes;
    std::vector<std::wstring> hidden;
};

struct TrayEntry {
    DWORD hWnd = 0;
    UINT uID = 0;
    bool hasGuid = false;
    GUID guid{};
    DWORD pid = 0;
    std::wstring processName;
    std::wstring tip;              // Last known tooltip.
    bool excluded = false;
    HICON original = nullptr;      // Copy of the original icon (owned by the mod).
    std::vector<BYTE> lastData;    // Last message with an icon (unmodified).
    DWORD cbData = 0;
    DWORD msgCb = 0;               // Size of this icon's messages.
    DWORD nidCbSize = 0;           // cbSize of the NOTIFYICONDATA.

    // Hidden programs.
    bool hidden = false;           // It's in the hidden list.
    bool hiddenApplied = false;    // Already removed from the tray.
    std::wstring hiddenTip;        // Tooltip that matched the hidden list.
    std::vector<BYTE> addData;     // Last NIM_ADD, to add it back.
    DWORD addCb = 0;
    std::vector<BYTE> versionData; // Last NIM_SETVERSION.
    DWORD versionCb = 0;

    // Icons that Explorer keeps from the first message (IsStickyIcon).
    uint64_t appliedHash = 0;      // Icon that Explorer has (0: unknown).
    bool askedToReAdd = false;     // TaskbarCreated was already sent.
};

struct EntryKey {
    DWORD hWnd;
    UINT uID;
    bool hasGuid;
    GUID guid;
};

SRWLOCK g_lock = SRWLOCK_INIT;
Settings g_settings;
std::vector<TrayEntry> g_entries;

std::atomic<HWND> g_trayWnd{nullptr};
std::atomic<bool> g_lightTheme{false};
UINT g_refreshMsg = 0;

// Second refresh shortly after a theme change, for icons that Explorer didn't
// update the first time.
constexpr UINT_PTR kRefreshTimerId = 0x4D545249;
constexpr UINT kRefreshDelayMs = 1500;

struct LockGuard {
    LockGuard() { AcquireSRWLockExclusive(&g_lock); }
    ~LockGuard() { ReleaseSRWLockExclusive(&g_lock); }
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;
};

// ---------------------------------------------------------------------------
// Utilities
// ---------------------------------------------------------------------------

bool IsLightTheme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return st == ERROR_SUCCESS && value != 0;
}

bool TargetIsWhite(ColorPref pref) {
    switch (pref) {
        case ColorPref::White:
            return true;
        case ColorPref::Black:
            return false;
        default:
            // Read it every time: an icon can arrive between the theme change
            // and its notification.
            return !IsLightTheme();
    }
}

std::wstring FileNameFromPath(PCWSTR path) {
    PCWSTR slash = wcsrchr(path, L'\\');
    return slash ? slash + 1 : path;
}

// Executable name without opening the process. Needed for processes running
// as SYSTEM or with higher privileges (for example, NVDisplay.Container.exe),
// which OpenProcess can't query from Explorer.
std::wstring GetProcessNameBySystemInfo(DWORD pid) {
    struct UNICODE_STRING_T {
        USHORT Length;
        USHORT MaximumLength;
        PWSTR Buffer;
    };
    struct SYSTEM_PROCESS_ID_INFORMATION_T {
        HANDLE ProcessId;
        UNICODE_STRING_T ImageName;
    };
    constexpr ULONG kSystemProcessIdInformation = 88;
    using NtQuerySystemInformation_t =
        LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

    static auto ntQuerySystemInformation =
        (NtQuerySystemInformation_t)GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    if (!ntQuerySystemInformation) {
        return L"";
    }

    WCHAR buffer[1024];
    SYSTEM_PROCESS_ID_INFORMATION_T info{};
    info.ProcessId = (HANDLE)(ULONG_PTR)pid;
    info.ImageName.Buffer = buffer;
    info.ImageName.MaximumLength = sizeof(buffer) - sizeof(WCHAR);
    if (ntQuerySystemInformation(kSystemProcessIdInformation, &info,
                                 sizeof(info), nullptr) < 0) {
        return L"";
    }
    buffer[info.ImageName.Length / sizeof(WCHAR)] = L'\0';
    return FileNameFromPath(buffer);
}

std::wstring GetProcessNameForWindow(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) {
        return L"";
    }

    std::wstring name;
    HANDLE process =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        WCHAR path[MAX_PATH * 2];
        DWORD size = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(process, 0, path, &size)) {
            name = FileNameFromPath(path);
        }
        CloseHandle(process);
    }

    if (name.empty()) {
        name = GetProcessNameBySystemInfo(pid);
    }
    return name;
}

bool IsInList(const std::wstring& name,
              const std::vector<std::wstring>& list) {
    if (name.empty()) {
        return false;
    }
    for (const auto& item : list) {
        if (_wcsicmp(name.c_str(), item.c_str()) == 0) {
            return true;
        }
    }
    return false;
}

bool IsExcludedName(const std::wstring& name, const Settings& settings) {
    return IsInList(name, settings.exclusions);
}

std::wstring Trim(const std::wstring& text) {
    size_t first = text.find_first_not_of(L" \t");
    if (first == std::wstring::npos) {
        return L"";
    }
    return text.substr(first, text.find_last_not_of(L" \t") - first + 1);
}

// Items are "program.exe" or "program.exe|part of the tooltip".
bool IsHiddenIcon(const std::wstring& name,
                  const std::wstring& tip,
                  const std::vector<std::wstring>& list) {
    if (name.empty()) {
        return false;
    }
    for (const auto& item : list) {
        size_t bar = item.find(L'|');
        std::wstring program = Trim(item.substr(0, bar));
        if (_wcsicmp(name.c_str(), program.c_str()) != 0) {
            continue;
        }
        std::wstring text =
            bar == std::wstring::npos ? L"" : Trim(item.substr(bar + 1));
        if (text.empty() ||
            FindStringOrdinal(FIND_FROMSTART, tip.c_str(), (int)tip.size(),
                              text.c_str(), (int)text.size(), TRUE) >= 0) {
            return true;
        }
    }
    return false;
}

// Once an icon matches, it stays hidden even if the program changes its
// tooltip later. Otherwise it would come and go.
void UpdateHidden(TrayEntry& e, const Settings& settings) {
    if (IsHiddenIcon(e.processName, e.tip, settings.hidden)) {
        e.hidden = true;
        e.hiddenTip = e.tip;
    } else {
        e.hidden = e.hidden && IsHiddenIcon(e.processName, e.hiddenTip,
                                            settings.hidden);
    }
}

Mode ResolveMode(const std::wstring& processName, const Settings& settings) {
    if (!processName.empty()) {
        for (const auto& [program, mode] : settings.programModes) {
            if (_wcsicmp(processName.c_str(), program.c_str()) == 0) {
                return mode;
            }
        }
    }
    return settings.mode;
}

bool KeyMatches(const TrayEntry& e, const EntryKey& k) {
    if (k.hasGuid) {
        return e.hasGuid && IsEqualGUID(e.guid, k.guid);
    }
    return !e.hasGuid && e.hWnd == k.hWnd && e.uID == k.uID;
}

TrayEntry* FindEntry(const EntryKey& k) {
    for (auto& e : g_entries) {
        if (KeyMatches(e, k)) {
            return &e;
        }
    }
    return nullptr;
}

void EraseEntry(size_t index) {
    if (g_entries[index].original) {
        DestroyIcon(g_entries[index].original);
    }
    g_entries.erase(g_entries.begin() + index);
}

// Forgets the icons of programs that ended without removing them (crashed or
// killed). Call it with the lock held: it invalidates TrayEntry pointers.
void PruneDeadEntries() {
    for (size_t i = g_entries.size(); i-- > 0;) {
        DWORD hWnd = g_entries[i].hWnd;
        if (hWnd && !IsWindow((HWND)ULongToHandle(hWnd))) {
            EraseEntry(i);
        }
    }
}

void ClearEntries() {
    LockGuard guard;
    for (auto& e : g_entries) {
        if (e.original) {
            DestroyIcon(e.original);
        }
    }
    g_entries.clear();
}

// ---------------------------------------------------------------------------
// Icon conversion
// ---------------------------------------------------------------------------

float PixelLum(DWORD px) {
    int r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
    return (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;
}

float PixelChroma(DWORD px) {
    int r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
    int mx = std::max(r, std::max(g, b));
    int mn = std::min(r, std::min(g, b));
    return (mx - mn) / 255.0f;
}

float SmoothStep(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Alpha-weighted median luminance: the color of the icon's body.
float BodyLuminance(const std::vector<DWORD>& color,
                    const std::vector<BYTE>& alpha) {
    double hist[256] = {};
    double total = 0;
    for (size_t i = 0; i < color.size(); i++) {
        if (!alpha[i]) {
            continue;
        }
        hist[(int)(PixelLum(color[i]) * 255.0f + 0.5f)] += alpha[i];
        total += alpha[i];
    }
    double acc = 0;
    for (int i = 0; i < 256; i++) {
        acc += hist[i];
        if (acc >= total / 2) {
            return i / 255.0f;
        }
    }
    return 0.0f;
}

// How much of a "glyph" a pixel is (0..1): white or light gray on a dark or
// colored body, or black or dark gray on a light body.
float GlyphAmount(DWORD px, float bodyLum) {
    float l = PixelLum(px);
    float neutral = 1.0f - SmoothStep(0.12f, 0.30f, PixelChroma(px));
    if (bodyLum < 0.6f) {
        return SmoothStep(0.62f, 0.80f, l) * neutral;
    }
    return (1.0f - SmoothStep(0.20f, 0.40f, l)) * neutral;
}

BITMAPINFO MakeBitmapInfo(int width, int height) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;  // Top-down.
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return bi;
}

struct IconPixels {
    int w = 0;
    int h = 0;
    std::vector<DWORD> color;  // BGRA, alpha is ignored (see `alpha`).
    std::vector<BYTE> alpha;
};

// Reads the icon's pixels and their transparency (from the alpha channel or,
// for old icons, from the mask).
bool ReadIconPixels(HICON src, IconPixels& px) {
    ICONINFO ii{};
    if (!GetIconInfo(src, &ii)) {
        return false;
    }

    bool ok = false;
    HDC screenDC = GetDC(nullptr);

    BITMAP bm{};
    HBITMAP ref = ii.hbmColor ? ii.hbmColor : ii.hbmMask;
    int w = 0, h = 0;
    if (ref && GetObjectW(ref, sizeof(bm), &bm)) {
        w = bm.bmWidth;
        h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
    }

    if (w > 0 && h > 0 && w <= 1024 && h <= 1024) {
        size_t count = (size_t)w * h;
        std::vector<DWORD> color(count, 0);
        std::vector<DWORD> mask(count, 0);
        bool haveMask = false;

        if (ii.hbmColor) {
            BITMAPINFO bi = MakeBitmapInfo(w, h);
            ok = GetDIBits(screenDC, ii.hbmColor, 0, h, color.data(), &bi,
                           DIB_RGB_COLORS) != 0;
            if (ok && ii.hbmMask) {
                BITMAPINFO bi2 = MakeBitmapInfo(w, h);
                haveMask = GetDIBits(screenDC, ii.hbmMask, 0, h, mask.data(),
                                     &bi2, DIB_RGB_COLORS) != 0;
            }
        } else {
            // Old monochrome icon: the mask holds AND (top) and XOR
            // (bottom).
            std::vector<DWORD> both(count * 2, 0);
            BITMAPINFO bi = MakeBitmapInfo(w, h * 2);
            ok = GetDIBits(screenDC, ii.hbmMask, 0, h * 2, both.data(), &bi,
                           DIB_RGB_COLORS) != 0;
            if (ok) {
                memcpy(mask.data(), both.data(), count * sizeof(DWORD));
                memcpy(color.data(), both.data() + count,
                       count * sizeof(DWORD));
                haveMask = true;
            }
        }

        if (ok) {
            bool hasAlpha = false;
            if (ii.hbmColor) {
                for (DWORD c : color) {
                    if (c >> 24) {
                        hasAlpha = true;
                        break;
                    }
                }
            }

            px.w = w;
            px.h = h;
            px.alpha.assign(count, 0);
            for (size_t i = 0; i < count; i++) {
                if (hasAlpha) {
                    px.alpha[i] = (BYTE)(color[i] >> 24);
                } else if (haveMask) {
                    px.alpha[i] = (mask[i] & 0x00FFFFFF) ? 0 : 255;
                } else {
                    px.alpha[i] = 255;
                }
            }
            px.color = std::move(color);
        }
    }

    ReleaseDC(nullptr, screenDC);
    if (ii.hbmColor) {
        DeleteObject(ii.hbmColor);
    }
    if (ii.hbmMask) {
        DeleteObject(ii.hbmMask);
    }
    return ok;
}

// The glyph to cut out must be inside the body. Light parts surrounded mostly
// by transparency (like the arrows of the Windows Update icon, next to its
// colored dot) are a shape of their own: this restores them in `keep`.
void RestoreOuterShapes(const IconPixels& px, std::vector<float>& keep) {
    const int w = px.w, h = px.h;
    std::vector<BYTE> visited(keep.size(), 0);
    auto isGlyph = [&](size_t i) { return px.alpha[i] && keep[i] < 0.95f; };

    std::vector<size_t> part;
    for (size_t start = 0; start < keep.size(); start++) {
        if (visited[start] || !isGlyph(start)) {
            continue;
        }
        part.assign(1, start);
        visited[start] = 1;
        size_t outside = 0, body = 0;
        for (size_t n = 0; n < part.size(); n++) {
            int cx = (int)(part[n] % w), cy = (int)(part[n] / w);
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (!dx && !dy) {
                        continue;
                    }
                    int x = cx + dx, y = cy + dy;
                    if (x < 0 || y < 0 || x >= w || y >= h) {
                        outside++;
                        continue;
                    }
                    size_t i = (size_t)y * w + x;
                    if (isGlyph(i)) {
                        if (!visited[i]) {
                            visited[i] = 1;
                            part.push_back(i);
                        }
                    } else if (px.alpha[i] < 64) {
                        outside++;
                    } else {
                        body++;
                    }
                }
            }
        }
        if (outside > body) {
            for (size_t i : part) {
                keep[i] = 1.0f;
            }
        }
    }
}

// Weight balancing: solid icons (the Steam disc, the RadeonTuner square)
// cover far more area than the thin-line native icons, so they look heavier
// even with the same color. This returns an opacity factor that lightens
// icons covering more than kTargetCoverage of their area. Native tray icons
// cover about 12-21%. `strength` (1-100) sets how much they can be lightened:
// down to 85% opacity at 50, 70% at 100.
float WeightBalanceFactor(const std::vector<BYTE>& alpha,
                          const std::vector<float>& keep,
                          int strength) {
    constexpr double kTargetCoverage = 0.30;
    if (alpha.empty() || strength <= 0) {
        return 1.0f;
    }
    double ink = 0;
    for (size_t i = 0; i < alpha.size(); i++) {
        ink += alpha[i] * keep[i];
    }
    double coverage = ink / (255.0 * alpha.size());
    if (coverage <= kTargetCoverage) {
        return 1.0f;
    }
    double minFactor = 1.0 - 0.3 * (strength / 100.0);
    // Softened (exponent < 1) so solid icons get lighter without turning a
    // washed-out gray.
    double factor = std::pow(kTargetCoverage / coverage, 0.5);
    return (float)std::max(factor, minFactor);
}

float PixelHue(DWORD px) {
    float r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
    float mx = std::max(r, std::max(g, b));
    float d = mx - std::min(r, std::min(g, b));
    if (d <= 0) {
        return 0;
    }
    float hue = mx == r   ? (g - b) / d
                : mx == g ? 2.0f + (b - r) / d
                          : 4.0f + (r - g) / d;
    return hue < 0 ? hue * 60.0f + 360.0f : hue * 60.0f;
}

float HueDistance(float a, float b) {
    float d = std::fabs(a - b);
    return std::min(d, 360.0f - d);
}

// Looks for a notification badge: a single small, compact colored spot in a
// corner of the icon, with a different color from the rest. Conservative on
// purpose: when in doubt (multicolored logos), there's no badge. Returns one
// byte per pixel, or an empty vector.
std::vector<BYTE> FindBadge(const IconPixels& px) {
    constexpr float kSameHue = 30.0f;
    const int w = px.w, h = px.h;
    const size_t count = (size_t)w * h;

    int left = w, top = h, right = -1, bottom = -1;
    size_t ink = 0;
    std::vector<BYTE> vivid(count, 0);
    std::vector<float> hue(count, 0.0f);
    for (size_t i = 0; i < count; i++) {
        if (px.alpha[i] < 64) {
            continue;
        }
        int x = (int)(i % w), y = (int)(i / w);
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
        ink++;
        hue[i] = PixelHue(px.color[i]);
        vivid[i] = px.alpha[i] >= 128 && PixelChroma(px.color[i]) >= 0.4f;
    }
    if (right < left) {
        return {};
    }
    const float iconW = (float)(right - left + 1);
    const float iconH = (float)(bottom - top + 1);

    std::vector<BYTE> visited(count, 0);
    std::vector<BYTE> badge;
    float badgeHue = 0;
    std::vector<size_t> part;
    for (size_t start = 0; start < count; start++) {
        if (visited[start] || !vivid[start]) {
            continue;
        }
        part.assign(1, start);
        visited[start] = 1;
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (size_t n = 0; n < part.size(); n++) {
            int cx = (int)(part[n] % w), cy = (int)(part[n] / w);
            x0 = std::min(x0, cx);
            x1 = std::max(x1, cx);
            y0 = std::min(y0, cy);
            y1 = std::max(y1, cy);
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int x = cx + dx, y = cy + dy;
                    if (x < 0 || y < 0 || x >= w || y >= h) {
                        continue;
                    }
                    size_t i = (size_t)y * w + x;
                    if (vivid[i] && !visited[i] &&
                        HueDistance(hue[i], hue[start]) <= kSameHue) {
                        visited[i] = 1;
                        part.push_back(i);
                    }
                }
            }
        }

        const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
        const float offX = std::fabs((x0 + x1) - (left + right)) / 2 / iconW;
        const float offY = std::fabs((y0 + y1) - (top + bottom)) / 2 / iconH;
        if (bw < 3 || bh < 3 || bw > 2 * bh || bh > 2 * bw ||
            offX < 0.15f || offY < 0.15f || bw > iconW * 0.65f ||
            bh > iconH * 0.65f) {
            continue;
        }

        // Fill the holes (the number inside the badge): whatever can't be
        // reached from the border of its box, enlarged by one pixel.
        const int gw = bw + 2, gh = bh + 2;
        std::vector<BYTE> box((size_t)gw * gh, 0);  // 1: part, 2: outside.
        for (size_t i : part) {
            box[(i / w - y0 + 1) * gw + (i % w - x0 + 1)] = 1;
        }
        std::vector<size_t> fill(1, 0);
        box[0] = 2;
        while (!fill.empty()) {
            size_t i = fill.back();
            fill.pop_back();
            int cx = (int)(i % gw), cy = (int)(i / gw);
            const int next[4][2] = {
                {cx - 1, cy}, {cx + 1, cy}, {cx, cy - 1}, {cx, cy + 1}};
            for (auto& [x, y] : next) {
                if (x >= 0 && y >= 0 && x < gw && y < gh &&
                    !box[(size_t)y * gw + x]) {
                    box[(size_t)y * gw + x] = 2;
                    fill.push_back((size_t)y * gw + x);
                }
            }
        }
        size_t area = 0;
        for (BYTE b : box) {
            area += b != 2;
        }

        if (area < iconW * iconH * 0.03f || area > iconW * iconH * 0.30f ||
            area < bw * bh * 0.65f) {
            continue;
        }
        if (!badge.empty()) {
            return {};  // Several candidates: it's a multicolored logo.
        }
        badge.assign(count, 0);
        badgeHue = hue[start];
        for (int y = 0; y < bh; y++) {
            for (int x = 0; x < bw; x++) {
                if (box[(size_t)(y + 1) * gw + x + 1] != 2) {
                    badge[(size_t)(y + y0) * w + x + x0] = 1;
                }
            }
        }
    }
    if (badge.empty()) {
        return {};
    }

    // Its color must not be used by the rest of the icon, and the rest must
    // have a single color. The rest must also be big enough; less so if it's
    // neutral, like the thin arrows of Windows Update.
    size_t badgeArea = 0, rest = 0, same = 0;
    size_t sectors[12] = {};
    for (size_t i = 0; i < count; i++) {
        if (badge[i]) {
            badgeArea++;
        } else if (vivid[i]) {
            rest++;
            same += HueDistance(hue[i], badgeHue) <= kSameHue;
            sectors[(int)(hue[i] / 30.0f) % 12]++;
        }
    }
    size_t mainColor = 0;
    for (int i = 0; i < 12; i++) {
        mainColor = std::max(
            mainColor,
            sectors[(i + 11) % 12] + sectors[i] + sectors[(i + 1) % 12]);
    }
    float minInk = rest > badgeArea * 0.1f ? 2.5f : 1.4f;
    if (same > badgeArea * 0.25f || rest - mainColor > rest * 0.2f ||
        ink < badgeArea * minInk) {
        return {};
    }

    // Add the smoothed edge.
    std::vector<BYTE> result = badge;
    for (size_t i = 0; i < count; i++) {
        if (badge[i] || !px.alpha[i] || PixelChroma(px.color[i]) < 0.15f ||
            HueDistance(PixelHue(px.color[i]), badgeHue) > kSameHue) {
            continue;
        }
        int cx = (int)(i % w), cy = (int)(i / w);
        for (int y = std::max(cy - 1, 0); y <= std::min(cy + 1, h - 1); y++) {
            for (int x = std::max(cx - 1, 0); x <= std::min(cx + 1, w - 1);
                 x++) {
                if (badge[(size_t)y * w + x]) {
                    result[i] = 1;
                }
            }
        }
    }
    return result;
}

HICON BuildMonochromeIcon(const IconPixels& source,
                          bool white,
                          Mode mode,
                          int opacity,
                          int balanceStrength,
                          bool keepBadges) {
    // The badge is taken out before converting the rest of the icon.
    IconPixels px = source;
    std::vector<BYTE> badge;
    if (keepBadges) {
        badge = FindBadge(source);
        for (size_t i = 0; i < badge.size(); i++) {
            if (badge[i]) {
                px.alpha[i] = 0;
            }
        }
    }

    const int w = px.w, h = px.h;
    const size_t count = (size_t)w * h;
    const auto& color = px.color;
    const auto& alpha = px.alpha;

    // Knockout mode: the icon's "body" (median luminance) is painted solid
    // and the glyph that contrasts with it is cut out.
    std::vector<float> keep(count, 1.0f);
    if (mode == Mode::Knockout) {
        float bodyLum = BodyLuminance(color, alpha);
        double total = 0, removed = 0;
        for (size_t i = 0; i < count; i++) {
            if (!alpha[i]) {
                continue;
            }
            keep[i] = 1.0f - GlyphAmount(color[i], bodyLum);
        }
        RestoreOuterShapes(px, keep);
        for (size_t i = 0; i < count; i++) {
            total += alpha[i];
            removed += alpha[i] * (1.0f - keep[i]);
        }
        // If almost everything would be removed, the icon has no body: keep
        // it as a silhouette.
        if (total <= 0 || removed > total * 0.6) {
            std::fill(keep.begin(), keep.end(), 1.0f);
        }
    }

    float opacityFactor = opacity / 255.0f;
    opacityFactor *= WeightBalanceFactor(alpha, keep, balanceStrength);

    int stride = ((w + 15) / 16) * 2;  // Rows aligned to WORD.
    std::vector<BYTE> maskBits((size_t)stride * h, 0);
    std::vector<DWORD> out(count, 0);

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            BYTE a = (BYTE)(alpha[i] * keep[i] * opacityFactor + 0.5f);

            if (!badge.empty() && badge[i]) {
                // Original color. Not lightened by the weight balancing.
                a = (BYTE)(source.alpha[i] * opacity / 255);
                if (a) {
                    DWORD rgb = color[i] & 0x00FFFFFF;
                    out[i] = ((DWORD)a << 24) |
                             (rgb == 0x00FFFFFF ? 0x00FEFEFE : rgb);
                    continue;
                }
            }

            if (a == 0) {
                maskBits[(size_t)y * stride + x / 8] |=
                    (BYTE)(0x80 >> (x % 8));
                continue;
            }

            BYTE gray;
            if (mode == Mode::Luminance) {
                float s = 0.35f + 0.65f * PixelLum(color[i]);
                float v = white ? s : 1.0f - s;
                gray = (BYTE)(v * 255.0f + 0.5f);
            } else {
                gray = white ? 255 : 0;
            }
            // Never pure white: Explorer repaints it on some Windows icons
            // (see IsStickyIcon).
            gray = std::min<BYTE>(gray, 254);

            out[i] = ((DWORD)a << 24) | ((DWORD)gray << 16) |
                     ((DWORD)gray << 8) | gray;
        }
    }

    HICON result = nullptr;
    HDC screenDC = GetDC(nullptr);
    BITMAPINFO bi = MakeBitmapInfo(w, h);
    void* bits = nullptr;
    HBITMAP hColor =
        CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP hMask = CreateBitmap(w, h, 1, 1, maskBits.data());
    if (hColor && hMask && bits) {
        memcpy(bits, out.data(), count * sizeof(DWORD));
        GdiFlush();
        ICONINFO newInfo{};
        newInfo.fIcon = TRUE;
        newInfo.hbmMask = hMask;
        newInfo.hbmColor = hColor;
        result = CreateIconIndirect(&newInfo);
    }
    if (hColor) {
        DeleteObject(hColor);
    }
    if (hMask) {
        DeleteObject(hMask);
    }
    ReleaseDC(nullptr, screenDC);
    return result;
}

// ---------------------------------------------------------------------------
// Cache of converted icons
//
// Programs with animated icons send the same frames over and over. The cache
// keeps each conversion, identified by a hash of the original icon's pixels
// plus the mode and color, and reuses it.
// ---------------------------------------------------------------------------

struct CacheItem {
    uint64_t key;
    HICON icon;
    uint64_t lastUse;
};

constexpr size_t kCacheMax = 64;

SRWLOCK g_cacheLock = SRWLOCK_INIT;
std::vector<CacheItem> g_cache;
uint64_t g_cacheTick = 0;

uint64_t HashIcon(const IconPixels& px,
                  bool white,
                  Mode mode,
                  int opacity,
                  int balanceStrength,
                  bool keepBadges) {
    // 64-bit FNV-1a.
    uint64_t hash = 0xcbf29ce484222325ull;
    auto mix = [&hash](const void* data, size_t size) {
        auto* p = static_cast<const BYTE*>(data);
        for (size_t i = 0; i < size; i++) {
            hash ^= p[i];
            hash *= 0x100000001b3ull;
        }
    };
    int header[7] = {px.w,    px.h,            white ? 1 : 0, (int)mode,
                     opacity, balanceStrength, keepBadges ? 1 : 0};
    mix(header, sizeof(header));
    mix(px.alpha.data(), px.alpha.size());
    for (size_t i = 0; i < px.color.size(); i++) {
        if (px.alpha[i]) {
            DWORD rgb = px.color[i] & 0x00FFFFFF;
            mix(&rgb, sizeof(rgb));
        }
    }
    return hash;
}

// Returns the monochrome icon from the cache or creates it. The icon belongs
// to the cache: callers must not destroy it.
HICON GetMonochromeIcon(HICON src,
                        bool white,
                        Mode mode,
                        int opacity,
                        int balanceStrength,
                        bool keepBadges) {
    IconPixels px;
    if (!ReadIconPixels(src, px)) {
        return nullptr;
    }

    uint64_t key = HashIcon(px, white, mode, opacity, balanceStrength,
                            keepBadges);

    AcquireSRWLockExclusive(&g_cacheLock);
    for (auto& item : g_cache) {
        if (item.key == key) {
            item.lastUse = ++g_cacheTick;
            HICON icon = item.icon;
            ReleaseSRWLockExclusive(&g_cacheLock);
            return icon;
        }
    }
    ReleaseSRWLockExclusive(&g_cacheLock);

    HICON icon = BuildMonochromeIcon(px, white, mode, opacity,
                                     balanceStrength, keepBadges);
    if (!icon) {
        return nullptr;
    }

    AcquireSRWLockExclusive(&g_cacheLock);
    if (g_cache.size() >= kCacheMax) {
        auto oldest = g_cache.begin();
        for (auto it = g_cache.begin(); it != g_cache.end(); ++it) {
            if (it->lastUse < oldest->lastUse) {
                oldest = it;
            }
        }
        // Explorer already copied the icon when it received it, so it can be
        // destroyed without affecting the tray.
        DestroyIcon(oldest->icon);
        g_cache.erase(oldest);
    }
    g_cache.push_back({key, icon, ++g_cacheTick});
    ReleaseSRWLockExclusive(&g_cacheLock);
    return icon;
}

void ClearCache() {
    AcquireSRWLockExclusive(&g_cacheLock);
    for (auto& item : g_cache) {
        DestroyIcon(item.icon);
    }
    g_cache.clear();
    ReleaseSRWLockExclusive(&g_cacheLock);
}

// ---------------------------------------------------------------------------
// Resending icons (theme change, settings, disabling)
// ---------------------------------------------------------------------------

// Sends the saved original icons to the tray again. If the subclass is
// active, they are converted the normal way; otherwise the originals are
// restored.
void ResendEntries(HWND tray, const EntryKey* only) {
    struct Item {
        std::vector<BYTE> data;
        DWORD cbData;
        HICON icon;
    };
    std::vector<Item> items;

    {
        LockGuard guard;
        if (!only) {
            PruneDeadEntries();
        }
        for (auto& e : g_entries) {
            if (!e.original || e.lastData.empty()) {
                continue;
            }
            if (only && !KeyMatches(e, *only)) {
                continue;
            }
            HICON copy = CopyIcon(e.original);
            if (copy) {
                items.push_back({e.lastData, e.cbData, copy});
            }
        }
    }

    for (auto& item : items) {
        auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(item.data.data());
        d->dwMessage = NIM_MODIFY;
        d->nid.uFlags = NIF_ICON | (d->nid.uFlags & NIF_GUID);
        d->nid.hIcon = HandleToUlong(item.icon);
        d->nid.dwState = 0;
        d->nid.dwStateMask = 0;

        COPYDATASTRUCT cds{};
        cds.dwData = kTrayCopyDataId;
        cds.cbData = item.cbData;
        cds.lpData = item.data.data();

        DWORD_PTR res = 0;
        SendMessageTimeoutW(tray, WM_COPYDATA,
                            (WPARAM)ULongToHandle(d->nid.hWnd), (LPARAM)&cds,
                            SMTO_ABORTIFHUNG, 2000, &res);
        if (!res) {
            Wh_Log(L"Explorer rejected the icon update (window %08X, id %u)",
                   d->nid.hWnd, d->nid.uID);
        }
        DestroyIcon(item.icon);
    }
}

// ---------------------------------------------------------------------------
// Hidden programs
// ---------------------------------------------------------------------------

UINT g_taskbarCreatedMsg = 0;

// NIM_DELETE message for an entry's icon.
std::vector<BYTE> BuildDeleteData(const TrayEntry& e) {
    std::vector<BYTE> data(std::max<size_t>(sizeof(TRAYNOTIFYDATA), e.msgCb),
                           0);
    auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(data.data());
    d->dwSignature = kTraySignature;
    d->dwMessage = NIM_DELETE;
    d->nid.cbSize = e.nidCbSize;
    d->nid.hWnd = e.hWnd;
    d->nid.uID = e.uID;
    if (e.hasGuid) {
        d->nid.uFlags = NIF_GUID;
        d->nid.guidItem = e.guid;
    }
    return data;
}

// Explorer treats a few Windows icons differently: in the light theme it
// repaints the first icon it receives (pure white -> COLOR_WINDOWTEXT), keeps
// that copy and ignores the following ones. NIM_MODIFY can't change them, so
// they have to be removed and added again.
bool IsStickyIcon(const EntryKey& key) {
    static constexpr GUID kStickyIcons[] = {
        // Safely Remove Hardware and Eject Media.
        {0x7820AE78, 0x23E3, 0x4229,
         {0x82, 0xC1, 0xE4, 0x1C, 0xB6, 0x7D, 0x5B, 0x9C}},
        // Windows Update.
        {0x7820AE81, 0x23E3, 0x4229,
         {0x82, 0xC1, 0xE4, 0x1C, 0xB6, 0x7D, 0x5B, 0x9C}},
        // Another one on Explorer's list.
        {0x3667182F, 0xD033, 0x4BEE,
         {0xBA, 0xE5, 0xF7, 0x08, 0xBB, 0xB2, 0x61, 0x01}},
    };
    if (!key.hasGuid) {
        return false;
    }
    for (const GUID& guid : kStickyIcons) {
        if (IsEqualGUID(guid, key.guid)) {
            return true;
        }
    }
    return false;
}

// Keeps the stored NIM_ADD up to date with a later NIM_MODIFY, so adding the
// icon back doesn't bring back an old tooltip or state.
void MergeIntoAddData(TrayEntry& e, const TRAYNOTIFYDATA& mod, DWORD cb) {
    if (e.addData.empty()) {
        return;
    }
    auto* add = reinterpret_cast<TRAYNOTIFYDATA*>(e.addData.data());
    UINT flags = mod.nid.uFlags;
    if (flags & NIF_MESSAGE) {
        add->nid.uCallbackMessage = mod.nid.uCallbackMessage;
    }
    if (flags & NIF_TIP) {
        memcpy(add->nid.szTip, mod.nid.szTip, sizeof(add->nid.szTip));
    }
    if ((flags & NIF_STATE) && cb >= kStateEnd) {
        DWORD mask = mod.nid.dwStateMask;
        add->nid.dwState =
            (add->nid.dwState & ~mask) | (mod.nid.dwState & mask);
        add->nid.dwStateMask |= mask;
    }
    add->nid.uFlags |=
        flags & (NIF_MESSAGE | NIF_TIP | NIF_STATE | NIF_SHOWTIP);
}

// Sends a message to Explorer's tray, bypassing the mod's logic. Only from the
// tray's thread (inside the subclass).
LRESULT SendToTray(HWND tray, std::vector<BYTE>& data, DWORD cb) {
    auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(data.data());
    COPYDATASTRUCT cds{};
    cds.dwData = kTrayCopyDataId;
    cds.cbData = cb;
    cds.lpData = data.data();
    return DefSubclassProc(tray, WM_COPYDATA,
                           (WPARAM)ULongToHandle(d->nid.hWnd), (LPARAM)&cds);
}

// Applies the hidden list to the known icons: removes the ones that become
// hidden and adds back the ones that no longer are. With `restoreAll` (when
// the mod is disabled) it adds back every icon that was removed.
void ApplyHiddenChanges(HWND tray, bool restoreAll) {
    struct Op {
        bool remove;
        DWORD appWnd;
        std::vector<BYTE> data;
        DWORD cb;
        std::vector<BYTE> version;
        DWORD versionCb;
        HICON icon;
    };
    std::vector<Op> ops;

    {
        LockGuard guard;
        PruneDeadEntries();
        for (auto& e : g_entries) {
            bool wantHidden = e.hidden && !restoreAll;
            if (wantHidden && !e.hiddenApplied) {
                if (restoreAll) {
                    continue;
                }
                e.hiddenApplied = true;
                ops.push_back({true, e.hWnd, BuildDeleteData(e), e.msgCb, {},
                               0, nullptr});
            } else if (!wantHidden && e.hiddenApplied) {
                e.hiddenApplied = false;
                HICON icon = e.original ? CopyIcon(e.original) : nullptr;
                ops.push_back({false, e.hWnd, e.addData, e.addCb,
                               e.versionData, e.versionCb, icon});
            }
        }
    }

    for (auto& op : ops) {
        if (op.remove) {
            SendToTray(tray, op.data, op.cb);
            continue;
        }

        if (op.data.empty()) {
            // We never saw its NIM_ADD: ask the program to send it again.
            if (g_taskbarCreatedMsg) {
                PostMessageW((HWND)ULongToHandle(op.appWnd),
                             g_taskbarCreatedMsg, 0, 0);
            }
            continue;
        }

        auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(op.data.data());
        d->dwMessage = NIM_ADD;
        if (op.icon) {
            d->nid.uFlags |= NIF_ICON;
            d->nid.hIcon = HandleToUlong(op.icon);
        } else {
            d->nid.uFlags &= ~NIF_ICON;
            d->nid.hIcon = 0;
        }

        COPYDATASTRUCT cds{};
        cds.dwData = kTrayCopyDataId;
        cds.cbData = op.cb;
        cds.lpData = op.data.data();
        DWORD_PTR res = 0;
        SendMessageTimeoutW(tray, WM_COPYDATA,
                            (WPARAM)ULongToHandle(op.appWnd), (LPARAM)&cds,
                            SMTO_ABORTIFHUNG, 2000, &res);

        if (!op.version.empty()) {
            COPYDATASTRUCT ver{};
            ver.dwData = kTrayCopyDataId;
            ver.cbData = op.versionCb;
            ver.lpData = op.version.data();
            SendMessageTimeoutW(tray, WM_COPYDATA,
                                (WPARAM)ULongToHandle(op.appWnd), (LPARAM)&ver,
                                SMTO_ABORTIFHUNG, 2000, &res);
        }

        if (op.icon) {
            DestroyIcon(op.icon);
        }
    }
}

// NIM_ADD message that puts an icon back with the given image.
bool BuildReAddData(const TrayEntry& e, HICON icon, std::vector<BYTE>& data) {
    if (e.addData.empty()) {
        return false;
    }
    data = e.addData;
    auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(data.data());
    d->dwMessage = NIM_ADD;
    // Without NIF_INFO, so an old notification isn't shown again.
    d->nid.uFlags = (d->nid.uFlags & ~NIF_INFO) | NIF_ICON;
    d->nid.hIcon = HandleToUlong(icon);
    return true;
}

// Called before forwarding a message with a new image for a sticky icon: makes
// Explorer forget the copy it kept. Only from the tray's thread.
void PrepareStickyIcon(HWND tray,
                       const EntryKey& key,
                       DWORD message,
                       HICON icon) {
    IconPixels px;
    if (!ReadIconPixels(icon, px)) {
        return;
    }
    uint64_t hash = HashIcon(px, false, Mode::Knockout, 0, 0, false);

    std::vector<BYTE> deleteData;
    std::vector<BYTE> addData;
    std::vector<BYTE> versionData;
    DWORD deleteCb = 0;
    DWORD addCb = 0;
    DWORD versionCb = 0;
    DWORD appWnd = 0;
    bool askToReAdd = false;
    {
        LockGuard guard;
        TrayEntry* e = FindEntry(key);
        if (!e || (message == NIM_MODIFY && e->appliedHash == hash)) {
            return;
        }
        appWnd = e->hWnd;
        if (message == NIM_ADD) {
            // The NIM_ADD itself comes next.
            e->appliedHash = hash;
        } else if (BuildReAddData(*e, icon, addData)) {
            e->appliedHash = hash;
            addCb = e->addCb;
            versionData = e->versionData;
            versionCb = e->versionCb;
        } else {
            // We never saw its NIM_ADD: ask for it, only once.
            askToReAdd = !e->askedToReAdd;
            e->askedToReAdd = true;
        }
        if (message == NIM_ADD || !addData.empty()) {
            deleteData = BuildDeleteData(*e);
            deleteCb = e->msgCb;
        }
    }

    if (!deleteData.empty()) {
        SendToTray(tray, deleteData, deleteCb);
    }
    if (!addData.empty()) {
        if (!SendToTray(tray, addData, addCb)) {
            Wh_Log(L"Failed to add the icon back (window %08X)", appWnd);
            askToReAdd = true;
        } else if (!versionData.empty()) {
            SendToTray(tray, versionData, versionCb);
        }
    }
    if (askToReAdd && g_taskbarCreatedMsg) {
        PostMessageW((HWND)ULongToHandle(appWnd), g_taskbarCreatedMsg, 0, 0);
    }
}

// Restores the original sticky icons when the mod is disabled (the subclass is
// already gone).
void RestoreStickyIcons(HWND tray) {
    struct Item {
        DWORD appWnd;
        HICON icon;
        std::vector<BYTE> messages[3];
        DWORD cb[3];
    };
    std::vector<Item> items;
    {
        LockGuard guard;
        for (auto& e : g_entries) {
            EntryKey key{e.hWnd, e.uID, e.hasGuid, e.guid};
            if (!IsStickyIcon(key) || !e.original) {
                continue;
            }
            HICON icon = CopyIcon(e.original);
            std::vector<BYTE> addData;
            if (!icon || !BuildReAddData(e, icon, addData)) {
                if (icon) {
                    DestroyIcon(icon);
                }
                continue;
            }
            items.push_back({e.hWnd,
                             icon,
                             {BuildDeleteData(e), std::move(addData),
                              e.versionData},
                             {e.msgCb, e.addCb, e.versionCb}});
        }
    }
    for (auto& item : items) {
        for (int i = 0; i < 3; i++) {
            if (item.messages[i].empty()) {
                continue;
            }
            COPYDATASTRUCT cds{};
            cds.dwData = kTrayCopyDataId;
            cds.cbData = item.cb[i];
            cds.lpData = item.messages[i].data();
            DWORD_PTR res = 0;
            SendMessageTimeoutW(tray, WM_COPYDATA,
                                (WPARAM)ULongToHandle(item.appWnd),
                                (LPARAM)&cds, SMTO_ABORTIFHUNG, 2000, &res);
        }
        DestroyIcon(item.icon);
    }
}

// ---------------------------------------------------------------------------
// Intercepting tray messages
// ---------------------------------------------------------------------------

LRESULT HandleTrayCopyData(HWND hWnd,
                           UINT uMsg,
                           WPARAM wParam,
                           LPARAM lParam,
                           const COPYDATASTRUCT* cds) {
    // Copy with a guaranteed minimum size, so the fields can be read without
    // going past the end of the buffer.
    std::vector<BYTE> buf(
        cds->cbData > sizeof(TRAYNOTIFYDATA) ? cds->cbData
                                             : sizeof(TRAYNOTIFYDATA),
        0);
    memcpy(buf.data(), cds->lpData, cds->cbData);
    auto* d = reinterpret_cast<TRAYNOTIFYDATA*>(buf.data());

    if (d->dwSignature != kTraySignature) {
        return DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    EntryKey key{};
    key.hWnd = d->nid.hWnd;
    key.uID = d->nid.uID;
    key.hasGuid = (d->nid.uFlags & NIF_GUID) && cds->cbData >= kGuidEnd;
    if (key.hasGuid) {
        key.guid = d->nid.guidItem;
    }

    DWORD message = d->dwMessage;

    if (message == NIM_DELETE) {
        LockGuard guard;
        if (TrayEntry* e = FindEntry(key)) {
            EraseEntry(e - g_entries.data());
        }
        return DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    bool sharedIcon = cds->cbData >= kStateEnd &&
                      (d->nid.dwState & d->nid.dwStateMask & NIS_SHAREDICON);
    bool isAddOrModify = message == NIM_ADD || message == NIM_MODIFY;
    bool hasIcon = isAddOrModify && (d->nid.uFlags & NIF_ICON) &&
                   d->nid.hIcon && !sharedIcon;
    HICON src = hasIcon ? (HICON)ULongToHandle(d->nid.hIcon) : nullptr;

    bool hidden;
    bool excluded;
    Mode mode;
    ColorPref colorPref;
    int opacityPercent;
    int balanceStrength;
    bool keepBadges;
    std::vector<BYTE> deleteData;
    DWORD deleteCb = 0;
    {
        LockGuard guard;
        TrayEntry* e = FindEntry(key);

        DWORD pid = 0;
        GetWindowThreadProcessId((HWND)ULongToHandle(key.hWnd), &pid);
        if (e && pid && (message == NIM_ADD || !key.hasGuid)) {
            if (e->pid != pid) {
                // The program was restarted, or its window handle now belongs
                // to another one: start from scratch.
                EraseEntry(e - g_entries.data());
                e = nullptr;
            } else {
                e->hWnd = key.hWnd;
            }
        }

        bool newTip = isAddOrModify && (d->nid.uFlags & NIF_TIP);
        WCHAR tip[ARRAYSIZE(d->nid.szTip)] = L"";
        if (newTip) {
            wcsncpy(tip, d->nid.szTip, ARRAYSIZE(tip) - 1);
        }

        if (!e) {
            PruneDeadEntries();
            TrayEntry entry;
            entry.pid = pid;
            entry.hWnd = key.hWnd;
            entry.uID = key.uID;
            entry.hasGuid = key.hasGuid;
            entry.guid = key.guid;
            entry.processName =
                GetProcessNameForWindow((HWND)ULongToHandle(key.hWnd));
            entry.excluded = IsExcludedName(entry.processName, g_settings);
            entry.tip = tip;
            UpdateHidden(entry, g_settings);
            Wh_Log(L"Icon from %s, text \"%s\" (hidden: %d)",
                   entry.processName.empty() ? L"(unknown)"
                                             : entry.processName.c_str(),
                   tip, entry.hidden);
            g_entries.push_back(std::move(entry));
            e = &g_entries.back();
        } else if (newTip && e->tip != tip) {
            e->tip = tip;
            UpdateHidden(*e, g_settings);
        }

        e->msgCb = cds->cbData;
        e->nidCbSize = d->nid.cbSize;
        if (message == NIM_ADD) {
            e->addData = buf;
            e->addCb = cds->cbData;
        } else if (message == NIM_MODIFY) {
            MergeIntoAddData(*e, *d, cds->cbData);
        } else if (message == NIM_SETVERSION) {
            e->versionData = buf;
            e->versionCb = cds->cbData;
        }

        if (hasIcon) {
            HICON copy = CopyIcon(src);
            if (copy) {
                if (e->original) {
                    DestroyIcon(e->original);
                }
                e->original = copy;
            }
            e->lastData = buf;
            e->cbData = cds->cbData;
        }

        hidden = e->hidden;
        if (hidden && !e->hiddenApplied) {
            // It may already be in the tray (mod enabled while the program
            // was running): remove it once.
            e->hiddenApplied = true;
            deleteData = BuildDeleteData(*e);
            deleteCb = e->msgCb;
        }

        excluded = e->excluded;
        mode = ResolveMode(e->processName, g_settings);
        colorPref = g_settings.color;
        opacityPercent = g_settings.opacity;
        balanceStrength =
            g_settings.balanceWeight ? g_settings.balanceStrength : 0;
        keepBadges = g_settings.keepBadges;
    }

    if (hidden) {
        if (!deleteData.empty()) {
            SendToTray(hWnd, deleteData, deleteCb);
        }
        // The program thinks it succeeded, but nothing reaches the tray.
        return TRUE;
    }

    bool sticky = hasIcon && IsStickyIcon(key);

    if (!hasIcon || excluded) {
        if (sticky) {
            PrepareStickyIcon(hWnd, key, message, src);
        }
        return DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    // Like the native Windows 11 icons: white at full opacity on dark, black
    // at about 89% opacity (#E4000000) on light.
    bool white = TargetIsWhite(colorPref);
    int opacity = (white ? 255 : 228) * opacityPercent / 100;
    HICON mono = GetMonochromeIcon(src, white, mode, opacity,
                                   balanceStrength, keepBadges);
    if (!mono) {
        return DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    d->nid.hIcon = HandleToUlong(mono);
    COPYDATASTRUCT modified = *cds;
    modified.lpData = buf.data();

    if (sticky) {
        PrepareStickyIcon(hWnd, key, message, mono);
    }

    // Explorer copies the icon; ours stays in the cache.
    LRESULT result =
        DefSubclassProc(hWnd, uMsg, wParam, (LPARAM)&modified);

    // NIM_ADD fails if the icon already existed (e.g. when reacting to
    // TaskbarCreated): in that case, force a NIM_MODIFY.
    if (message == NIM_ADD && !result) {
        ResendEntries(hWnd, &key);
    }

    return result;
}

LRESULT CALLBACK TraySubclassProc(HWND hWnd,
                                  UINT uMsg,
                                  WPARAM wParam,
                                  LPARAM lParam,
                                  DWORD_PTR /*dwRefData*/) {
    if (uMsg == WM_COPYDATA) {
        auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (cds && cds->dwData == kTrayCopyDataId && cds->lpData &&
            cds->cbData >= kMinSize) {
            return HandleTrayCopyData(hWnd, uMsg, wParam, lParam, cds);
        }
    } else if (uMsg == WM_SETTINGCHANGE) {
        if (lParam &&
            lstrcmpiW(reinterpret_cast<PCWSTR>(lParam),
                      L"ImmersiveColorSet") == 0) {
            bool light = IsLightTheme();
            if (g_lightTheme.exchange(light) != light) {
                PostMessageW(hWnd, g_refreshMsg, 0, 0);
                SetTimer(hWnd, kRefreshTimerId, kRefreshDelayMs, nullptr);
            }
        }
    } else if (uMsg == WM_TIMER && wParam == kRefreshTimerId) {
        KillTimer(hWnd, kRefreshTimerId);
        ResendEntries(hWnd, nullptr);
        return 0;
    } else if (g_refreshMsg && uMsg == g_refreshMsg) {
        if (wParam == 1) {  // The mod is being disabled.
            KillTimer(hWnd, kRefreshTimerId);
            return 0;
        }
        ApplyHiddenChanges(hWnd, false);
        ResendEntries(hWnd, nullptr);
        return 0;
    } else if (uMsg == WM_NCDESTROY) {
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(hWnd,
                                                         TraySubclassProc);
        g_trayWnd = nullptr;
        ClearEntries();
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

void AttachToTray(HWND hwnd) {
    if (g_trayWnd.load()) {
        return;
    }
    if (WindhawkUtils::SetWindowSubclassFromAnyThread(hwnd, TraySubclassProc,
                                                      0)) {
        g_trayWnd = hwnd;
        Wh_Log(L"Subclass installed on Shell_TrayWnd %p", hwnd);
    } else {
        Wh_Log(L"Failed to install the subclass on Shell_TrayWnd");
    }
}

void CheckNewWindow(HWND hwnd) {
    if (g_trayWnd.load()) {
        return;
    }
    WCHAR cls[32];
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) &&
        wcscmp(cls, L"Shell_TrayWnd") == 0) {
        AttachToTray(hwnd);
    }
}

// Asks programs to register their icons again, so the ones already in the
// tray when the mod is enabled can be converted.
BOOL CALLBACK NotifyWindowProc(HWND hwnd, LPARAM lParam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    bool notify = pid && pid != GetCurrentProcessId();
    if (pid == GetCurrentProcessId()) {
        // Explorer's own windows are skipped, except the one that owns the
        // "Safely Remove Hardware" icon.
        WCHAR cls[32];
        notify = GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) &&
                 wcscmp(cls, L"SystemTray_Main") == 0;
    }
    if (notify) {
        PostMessageW(hwnd, (UINT)lParam, 0, 0);
    }
    return TRUE;
}

void AskAppsToReAddIcons() {
    UINT msg = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg) {
        EnumWindows(NotifyWindowProc, (LPARAM)msg);
    }
}

// ---------------------------------------------------------------------------
// Window creation hooks (in case the mod loads before the taskbar)
// ---------------------------------------------------------------------------

using CreateWindowExW_t = decltype(&CreateWindowExW);
CreateWindowExW_t CreateWindowExW_Original;

HWND WINAPI CreateWindowExW_Hook(DWORD dwExStyle,
                                 LPCWSTR lpClassName,
                                 LPCWSTR lpWindowName,
                                 DWORD dwStyle,
                                 int X,
                                 int Y,
                                 int nWidth,
                                 int nHeight,
                                 HWND hWndParent,
                                 HMENU hMenu,
                                 HINSTANCE hInstance,
                                 LPVOID lpParam) {
    HWND hwnd = CreateWindowExW_Original(dwExStyle, lpClassName, lpWindowName,
                                         dwStyle, X, Y, nWidth, nHeight,
                                         hWndParent, hMenu, hInstance, lpParam);
    if (hwnd && !hWndParent) {
        CheckNewWindow(hwnd);
    }
    return hwnd;
}

using CreateWindowInBand_t = HWND(WINAPI*)(DWORD dwExStyle,
                                           LPCWSTR lpClassName,
                                           LPCWSTR lpWindowName,
                                           DWORD dwStyle,
                                           int X,
                                           int Y,
                                           int nWidth,
                                           int nHeight,
                                           HWND hWndParent,
                                           HMENU hMenu,
                                           HINSTANCE hInstance,
                                           LPVOID lpParam,
                                           DWORD dwBand);
CreateWindowInBand_t CreateWindowInBand_Original;

HWND WINAPI CreateWindowInBand_Hook(DWORD dwExStyle,
                                    LPCWSTR lpClassName,
                                    LPCWSTR lpWindowName,
                                    DWORD dwStyle,
                                    int X,
                                    int Y,
                                    int nWidth,
                                    int nHeight,
                                    HWND hWndParent,
                                    HMENU hMenu,
                                    HINSTANCE hInstance,
                                    LPVOID lpParam,
                                    DWORD dwBand) {
    HWND hwnd = CreateWindowInBand_Original(
        dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight,
        hWndParent, hMenu, hInstance, lpParam, dwBand);
    if (hwnd && !hWndParent) {
        CheckNewWindow(hwnd);
    }
    return hwnd;
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

Mode ParseMode(PCWSTR value) {
    if (value && wcscmp(value, L"luminance") == 0) {
        return Mode::Luminance;
    }
    if (value && wcscmp(value, L"silhouette") == 0) {
        return Mode::Silhouette;
    }
    return Mode::Knockout;
}

Settings LoadSettings() {
    Settings s;

    PCWSTR mode = Wh_GetStringSetting(L"mode");
    s.mode = ParseMode(mode);
    Wh_FreeStringSetting(mode);

    PCWSTR color = Wh_GetStringSetting(L"color");
    if (color && wcscmp(color, L"white") == 0) {
        s.color = ColorPref::White;
    } else if (color && wcscmp(color, L"black") == 0) {
        s.color = ColorPref::Black;
    }
    Wh_FreeStringSetting(color);

    // 0 means the setting isn't stored yet (mod updated from an older
    // version): use the default.
    int opacity = Wh_GetIntSetting(L"opacity");
    s.opacity = opacity <= 0 ? 100 : std::clamp(opacity, 10, 100);

    s.balanceWeight = Wh_GetIntSetting(L"balanceWeight") != 0;
    // 0 means the setting isn't stored yet: use the default.
    int strength = Wh_GetIntSetting(L"balanceStrength");
    s.balanceStrength = strength <= 0 ? 50 : std::clamp(strength, 1, 100);

    s.keepBadges = Wh_GetIntSetting(L"keepBadges") != 0;

    for (int i = 0;; i++) {
        PCWSTR item = Wh_GetStringSetting(L"exclusions[%d]", i);
        bool hasItem = item && *item;
        if (hasItem) {
            s.exclusions.push_back(item);
        }
        Wh_FreeStringSetting(item);
        if (!hasItem) {
            break;
        }
    }

    for (int i = 0;; i++) {
        PCWSTR program = Wh_GetStringSetting(L"programModes[%d].program", i);
        bool hasItem = program && *program;
        if (hasItem) {
            PCWSTR mode = Wh_GetStringSetting(L"programModes[%d].mode", i);
            s.programModes.emplace_back(program, ParseMode(mode));
            Wh_FreeStringSetting(mode);
        }
        Wh_FreeStringSetting(program);
        if (!hasItem) {
            break;
        }
    }

    for (int i = 0;; i++) {
        PCWSTR item = Wh_GetStringSetting(L"hidden[%d]", i);
        bool hasItem = item && *item;
        if (hasItem) {
            s.hidden.push_back(item);
        }
        Wh_FreeStringSetting(item);
        if (!hasItem) {
            break;
        }
    }

    return s;
}

// ---------------------------------------------------------------------------
// Mod lifecycle
// ---------------------------------------------------------------------------

BOOL Wh_ModInit() {
    Wh_Log(L"Init");

    {
        LockGuard guard;
        g_settings = LoadSettings();
    }
    g_lightTheme = IsLightTheme();
    g_refreshMsg = RegisterWindowMessageW(L"Windhawk_MonochromeTray_Refresh");
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    Wh_SetFunctionHook((void*)CreateWindowExW, (void*)CreateWindowExW_Hook,
                       (void**)&CreateWindowExW_Original);

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        void* createInBand = (void*)GetProcAddress(user32, "CreateWindowInBand");
        if (createInBand) {
            Wh_SetFunctionHook(createInBand, (void*)CreateWindowInBand_Hook,
                               (void**)&CreateWindowInBand_Original);
        }
    }

    return TRUE;
}

void Wh_ModAfterInit() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) {
        return;  // The taskbar doesn't exist yet: the hooks will catch it.
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    if (pid != GetCurrentProcessId()) {
        return;  // Another explorer.exe process (folder windows).
    }

    AttachToTray(tray);
    if (g_trayWnd.load()) {
        AskAppsToReAddIcons();
    }
}

void Wh_ModSettingsChanged() {
    Wh_Log(L"SettingsChanged");

    {
        LockGuard guard;
        g_settings = LoadSettings();
        for (auto& e : g_entries) {
            e.excluded = IsExcludedName(e.processName, g_settings);
            UpdateHidden(e, g_settings);
        }
    }
    g_lightTheme = IsLightTheme();

    // Icons can only be removed from the tray on its own thread, so the full
    // refresh runs there.
    if (HWND tray = g_trayWnd.load()) {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(tray, g_refreshMsg, 0, 0, SMTO_ABORTIFHUNG, 5000,
                            &res);
    }
}

void Wh_ModUninit() {
    Wh_Log(L"Uninit");

    HWND tray = g_trayWnd.load();
    if (tray) {
        // Timers can only be stopped from the window's own thread.
        DWORD_PTR res = 0;
        SendMessageTimeoutW(tray, g_refreshMsg, 1, 0, SMTO_ABORTIFHUNG, 2000,
                            &res);
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(tray,
                                                         TraySubclassProc);
        // Without the subclass, this adds back the hidden icons and restores
        // the originals.
        ApplyHiddenChanges(tray, true);
        ResendEntries(tray, nullptr);
        RestoreStickyIcons(tray);
        g_trayWnd = nullptr;
    }

    ClearEntries();
    ClearCache();
}
