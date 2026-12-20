/*
 * hoi4_plugin_toast.dll —— 钢铁雄心4 插件加载提示（独立 DLL）
 * 作者：海藻怡
 * SPDX-License-Identifier: MIT
 *
 * 用法：
 *   1) 把本 DLL 放到 <游戏目录>\plugins\hoi4_plugin_toast.dll
 *   2) 现有 version.dll 会自动把 plugins\*.dll 载入游戏进程，无需修改 version.dll
 *   3) 本 DLL 不主动 LoadLibrary 其他插件，也不 Hook 游戏/ImGui，只在游戏主窗口出现后：
 *        - 枚举当前进程已加载的模块
 *        - 和 plugins\*.dll 取交集（即真正加载成功的插件）
 *        - 排除本 DLL 自身
 *        - 按本地化表显示名称；没有条目就直接显示 DLL 文件名
 *   4) 用单个置顶分层窗口显示黑底白字列表，淡入 -> 停留 3 秒 -> 淡出
 *
 * 本地化：<plugins>\hoi4_plugin_toast\loc\zh_cn.ini
 *   每行格式：dll文件名=显示名称
 *   例：hoi4_imgui_loc.dll=ImGui 本地化插件
 *
 * 配置：<plugins>\hoi4_plugin_toast\config.ini
 *   [toast]
 *   sound=1                    ; 1=弹窗时播放音效，0=静音
 *   sound_file=sound\ui_sound.wav
 *   volume=80                  ; 0-100
 *   delay_ms=5000              ; 游戏进程启动后延迟 5 秒弹出
 *   hold_ms=8000               ; 完全显示停留 8 秒
 *   fade_in_ms=3000            ; 淡入 3 秒（不计入停留时间）
 *   fade_out_ms=3000           ; 淡出 3 秒（不计入停留时间）
 *   margin=24                  ; 距离游戏窗口右上角的边距（96 DPI 下的像素，会随 DPI 缩放）
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <tlhelp32.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_TOAST_ITEMS 128
#define LOC_KEY_MAX 260
#define LOC_VAL_MAX 512
#define PATH_MAX_W 1024
#define MODULE_NAME_MAX 512

/* ===================== 全局状态 ===================== */
static HINSTANCE g_hinst = NULL;

static wchar_t g_plugins_dir[PATH_MAX_W];     /* ...\plugins\，含结尾反斜杠 */
static wchar_t g_data_dir[PATH_MAX_W];        /* ...\plugins\hoi4_plugin_toast */
static wchar_t g_loc_file[PATH_MAX_W];        /* ...\loc\zh_cn.ini */
static wchar_t g_config_file[PATH_MAX_W];     /* ...\config.ini */
static wchar_t g_log_file[PATH_MAX_W];        /* ...\hoi4_plugin_toast.log */
static wchar_t g_self_name[MAX_PATH];         /* hoi4_plugin_toast.dll */

static int g_cfg_sound = 1;
static int g_cfg_volume = 80;
static int g_cfg_hold_ms = 8000;
static int g_cfg_fade_in_ms = 3000;
static int g_cfg_fade_out_ms = 3000;
static int g_cfg_delay_ms = 5000;
static int g_cfg_margin = 24;
static wchar_t g_cfg_sound_rel[PATH_MAX_W] = L"sound\\ui_sound.wav";
static wchar_t g_cfg_sound_path[PATH_MAX_W] = L"";
static unsigned char *g_sound_buf = NULL; /* PlaySound(SND_MEMORY|SND_ASYNC) 期间必须保持有效 */
static volatile LONG g_toast_state = 0; /* 0=初始化中 1=OK 2=FAIL */
static char g_toast_status_msg[256] = "plugin toaster initializing";

typedef struct {
    wchar_t key[LOC_KEY_MAX];
    wchar_t val[LOC_VAL_MAX];
} LocEntry;

static LocEntry g_loc[MAX_TOAST_ITEMS];
static int g_loc_count = 0;

typedef struct {
    wchar_t dll[MAX_PATH];
    wchar_t display[LOC_VAL_MAX];
} ToastItem;

static ToastItem g_items[MAX_TOAST_ITEMS];
static int g_item_count = 0;

/* UI 绘制状态（只有一个弹窗） */
static HFONT g_font = NULL;
static int g_row_h = 38;
static int g_pad_x = 18;
static int g_pad_y = 12;
static int g_wnd_w = 320;
static int g_wnd_h = 80;
static ULONGLONG g_anim_start = 0;
static const wchar_t *g_toast_class = L"Hoi4PluginToastWnd";

/* ===================== 日志 ===================== */
static void log_msg(const wchar_t *msg) {
    if (!g_log_file[0] || !msg) return;

    int bytes = WideCharToMultiByte(CP_UTF8, 0, msg, -1, NULL, 0, NULL, NULL);
    if (bytes <= 1) return;

    char *buf = (char *)malloc((size_t)bytes);
    if (!buf) return;
    WideCharToMultiByte(CP_UTF8, 0, msg, -1, buf, bytes, NULL, NULL);

    HANDLE h = CreateFileW(g_log_file, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, buf, (DWORD)(bytes - 1), &written, NULL);
        WriteFile(h, "\r\n", 2, &written, NULL);
        CloseHandle(h);
    }
    free(buf);
}

static void log_fmt(const wchar_t *fmt, ...) {
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, (sizeof(buf) / sizeof(buf[0])) - 1, fmt, ap);
    va_end(ap);
    buf[(sizeof(buf) / sizeof(buf[0])) - 1] = 0;
    log_msg(buf);
}

/* ===================== 字符串 / 文件工具 ===================== */
static void trim_inplace(wchar_t *s) {
    if (!s) return;
    wchar_t *p = s;
    while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n' || *p == 0xFEFF) p++;
    if (p != s) memmove(s, p, (wcslen(p) + 1) * sizeof(wchar_t));
    size_t n = wcslen(s);
    while (n > 0) {
        wchar_t c = s[n - 1];
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0xFEFF) {
            s[--n] = 0;
        } else {
            break;
        }
    }
}

static const wchar_t *path_basename(const wchar_t *path) {
    if (!path) return L"";
    const wchar_t *base = path;
    for (const wchar_t *p = path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') base = p + 1;
    }
    return base;
}

/* 读取文本文件并转成 UTF-16；支持 UTF-8（带/不带 BOM）、UTF-16LE BOM、ANSI 回退 */
static wchar_t *read_text_file_w(const wchar_t *path) {
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 4 * 1024 * 1024) {
        CloseHandle(h);
        return NULL;
    }

    DWORD len = (DWORD)size.QuadPart;
    unsigned char *raw = (unsigned char *)malloc((size_t)len + 2);
    if (!raw) {
        CloseHandle(h);
        return NULL;
    }

    DWORD got = 0;
    BOOL ok = ReadFile(h, raw, len, &got, NULL);
    CloseHandle(h);
    if (!ok || got == 0) {
        free(raw);
        return NULL;
    }
    raw[got] = 0;
    raw[got + 1] = 0;

    /* UTF-16LE BOM */
    if (got >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t chars = (size_t)(got - 2) / 2;
        wchar_t *out = (wchar_t *)malloc((chars + 1) * sizeof(wchar_t));
        if (!out) {
            free(raw);
            return NULL;
        }
        memcpy(out, raw + 2, chars * sizeof(wchar_t));
        out[chars] = 0;
        free(raw);
        return out;
    }

    const unsigned char *start = raw;
    DWORD text_len = got;
    /* UTF-8 BOM */
    if (got >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        start += 3;
        text_len -= 3;
    }

    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                   (const char *)start, (int)text_len, NULL, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (wlen <= 0) {
        cp = CP_ACP;
        flags = 0;
        wlen = MultiByteToWideChar(cp, flags, (const char *)start, (int)text_len, NULL, 0);
    }
    if (wlen <= 0) {
        free(raw);
        return NULL;
    }

    wchar_t *out = (wchar_t *)malloc((size_t)(wlen + 1) * sizeof(wchar_t));
    if (!out) {
        free(raw);
        return NULL;
    }
    MultiByteToWideChar(cp, flags, (const char *)start, (int)text_len, out, wlen);
    out[wlen] = 0;
    free(raw);
    return out;
}

/* ===================== 音效（WAV 内存播放 + 软件音量） ===================== */
static unsigned char *read_binary_file(const wchar_t *path, DWORD *out_size) {
    if (out_size) *out_size = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 32 * 1024 * 1024) {
        CloseHandle(h);
        return NULL;
    }

    DWORD len = (DWORD)size.QuadPart;
    unsigned char *buf = (unsigned char *)malloc((size_t)len + 8);
    if (!buf) {
        CloseHandle(h);
        return NULL;
    }

    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, len, &got, NULL);
    CloseHandle(h);
    if (!ok || got < 12) {
        free(buf);
        return NULL;
    }
    if (out_size) *out_size = got;
    return buf;
}

static WORD rd_u16(const unsigned char *p) {
    return (WORD)((WORD)p[0] | ((WORD)p[1] << 8));
}

static DWORD rd_u32(const unsigned char *p) {
    return (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}

/* 按 volume(0-100) 对 PCM WAV 的 data 块做软件衰减；成功返回 1 */
static int apply_wav_volume(unsigned char *buf, DWORD size, int volume) {
    if (!buf || size < 12) return 0;
    if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) return 0;

    WORD format = 0, channels = 0, bits = 0;
    unsigned char *data = NULL;
    DWORD data_size = 0;
    DWORD pos = 12;

    while (pos + 8 <= size) {
        const unsigned char *id = buf + pos;
        DWORD csize = rd_u32(buf + pos + 4);
        DWORD body = pos + 8;
        if (body > size || csize > size - body) break;

        if (memcmp(id, "fmt ", 4) == 0 && csize >= 16) {
            format = rd_u16(buf + body + 0);
            channels = rd_u16(buf + body + 2);
            bits = rd_u16(buf + body + 14);
        } else if (memcmp(id, "data", 4) == 0) {
            data = buf + body;
            data_size = csize;
            break;
        }
        pos = body + csize + (csize & 1u);
    }

    if (!data || !data_size) return 0;
    if (format != 1) {
        log_fmt(L"[toast] sound: unsupported wav format=%u (only PCM), play without volume scaling", format);
        return 1;
    }
    if (volume <= 0) {
        memset(data, (bits == 8) ? 0x80 : 0x00, data_size);
        return 1;
    }
    if (volume >= 100) return 1;
    (void)channels;

    switch (bits) {
    case 8: {
        for (DWORD i = 0; i < data_size; ++i) {
            int s = (int)data[i] - 128;
            s = s * volume / 100;
            data[i] = (unsigned char)(s + 128);
        }
        return 1;
    }
    case 16: {
        DWORD samples = data_size / 2;
        for (DWORD i = 0; i < samples; ++i) {
            unsigned char *p = data + i * 2;
            int16_t s = (int16_t)((WORD)p[0] | ((WORD)p[1] << 8));
            int32_t v = (int32_t)s * volume / 100;
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            uint16_t u = (uint16_t)(int16_t)v;
            p[0] = (unsigned char)(u & 0xFF);
            p[1] = (unsigned char)((u >> 8) & 0xFF);
        }
        return 1;
    }
    case 24: {
        DWORD samples = data_size / 3;
        for (DWORD i = 0; i < samples; ++i) {
            unsigned char *p = data + i * 3;
            int32_t s = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
            if (s & 0x800000) s |= ~0xFFFFFF;
            int64_t v = (int64_t)s * volume / 100;
            if (v > 8388607) v = 8388607;
            if (v < -8388608) v = -8388608;
            p[0] = (unsigned char)(v & 0xFF);
            p[1] = (unsigned char)((v >> 8) & 0xFF);
            p[2] = (unsigned char)((v >> 16) & 0xFF);
        }
        return 1;
    }
    case 32: {
        DWORD samples = data_size / 4;
        for (DWORD i = 0; i < samples; ++i) {
            unsigned char *p = data + i * 4;
            int32_t s = (int32_t)rd_u32(p);
            int64_t v = (int64_t)s * volume / 100;
            if (v > 2147483647LL) v = 2147483647LL;
            if (v < -2147483648LL) v = -2147483648LL;
            int32_t sv = (int32_t)v;
            p[0] = (unsigned char)(sv & 0xFF);
            p[1] = (unsigned char)((sv >> 8) & 0xFF);
            p[2] = (unsigned char)((sv >> 16) & 0xFF);
            p[3] = (unsigned char)(((uint32_t)sv >> 24) & 0xFF);
        }
        return 1;
    }
    default:
        log_fmt(L"[toast] sound: unsupported bits=%u, play without volume scaling", bits);
        return 1;
    }
}

static void play_toast_sound(void) {
    if (!g_cfg_sound || g_cfg_volume <= 0) return;

    DWORD size = 0;
    unsigned char *buf = read_binary_file(g_cfg_sound_path, &size);
    if (buf) {
        if (apply_wav_volume(buf, size, g_cfg_volume)) {
            if (g_sound_buf) free(g_sound_buf);
            g_sound_buf = buf;
            BOOL ok = PlaySoundW((LPCWSTR)g_sound_buf, NULL,
                                 SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
            log_fmt(L"[toast] sound: file=%s volume=%d play=%d",
                    g_cfg_sound_path, g_cfg_volume, ok ? 1 : 0);
            return;
        }
        log_fmt(L"[toast] sound: not a valid PCM wav: %s", g_cfg_sound_path);
        free(buf);
    } else {
        log_fmt(L"[toast] sound: file missing/unreadable: %s", g_cfg_sound_path);
    }

    /* 找不到或无法读取指定 WAV 时，回退到系统提示音 */
    BOOL ok = PlaySoundW(L"SystemAsterisk", NULL,
                         SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
    if (!ok) MessageBeep(MB_ICONINFORMATION);
    log_fmt(L"[toast] sound: fallback system sound play=%d", ok ? 1 : 0);
}

/* ===================== 进程启动计时 ===================== */
static ULONGLONG filetime_to_u64(const FILETIME *ft) {
    return ((ULONGLONG)ft->dwHighDateTime << 32) | (ULONGLONG)ft->dwLowDateTime;
}

/* 等到“当前进程创建后 delay_ms 毫秒”；再返回 */
static void wait_process_start_delay(int delay_ms) {
    if (delay_ms <= 0) return;
    FILETIME create_ft, exit_ft, kernel_ft, user_ft;
    if (!GetProcessTimes(GetCurrentProcess(), &create_ft, &exit_ft, &kernel_ft, &user_ft)) {
        Sleep((DWORD)delay_ms);
        return;
    }
    ULONGLONG start = filetime_to_u64(&create_ft);
    ULONGLONG target = start + (ULONGLONG)delay_ms * 10000ULL;
    for (;;) {
        FILETIME now_ft;
        GetSystemTimeAsFileTime(&now_ft);
        ULONGLONG now = filetime_to_u64(&now_ft);
        if (now >= target) break;
        ULONGLONG remain_ms = (target - now) / 10000ULL;
        DWORD sleep_ms = (remain_ms > 50) ? 50 : (DWORD)remain_ms;
        if (sleep_ms < 1) sleep_ms = 1;
        Sleep(sleep_ms);
    }
}

/* ===================== 路径 / 配置 ===================== */
static int init_paths(HINSTANCE hinst) {
    wchar_t dll_path[PATH_MAX_W];
    DWORD n = GetModuleFileNameW((HMODULE)hinst, dll_path, PATH_MAX_W);
    if (n == 0 || n >= PATH_MAX_W) return 0;

    wchar_t *slash = wcsrchr(dll_path, L'\\');
    if (!slash) return 0;

    wcsncpy(g_self_name, slash + 1, MAX_PATH - 1);
    g_self_name[MAX_PATH - 1] = 0;
    *slash = 0;

    swprintf(g_plugins_dir, PATH_MAX_W, L"%s\\", dll_path);
    swprintf(g_data_dir, PATH_MAX_W, L"%s\\hoi4_plugin_toast", dll_path);

    CreateDirectoryW(g_data_dir, NULL);

    wchar_t loc_dir[PATH_MAX_W];
    swprintf(loc_dir, PATH_MAX_W, L"%s\\loc", g_data_dir);
    CreateDirectoryW(loc_dir, NULL);

    swprintf(g_loc_file, PATH_MAX_W, L"%s\\loc\\zh_cn.ini", g_data_dir);
    swprintf(g_config_file, PATH_MAX_W, L"%s\\config.ini", g_data_dir);
    swprintf(g_log_file, PATH_MAX_W, L"%s\\hoi4_plugin_toast.log", g_data_dir);
    return 1;
}

static void resolve_sound_path(void) {
    wchar_t rel[PATH_MAX_W];
    GetPrivateProfileStringW(L"toast", L"sound_file", L"sound\\ui_sound.wav",
                             rel, PATH_MAX_W, g_config_file);
    trim_inplace(rel);
    if (!rel[0]) wcscpy(rel, L"sound\\ui_sound.wav");
    for (wchar_t *p = rel; *p; ++p) {
        if (*p == L'/') *p = L'\\';
    }
    wcsncpy(g_cfg_sound_rel, rel, PATH_MAX_W - 1);
    g_cfg_sound_rel[PATH_MAX_W - 1] = 0;

    /* 绝对路径（X:\... 或 UNC \\...）直接使用，否则以 hoi4_plugin_toast 数据目录为基准 */
    int is_abs = ((rel[0] && rel[1] == L':' && (rel[2] == L'\\' || rel[2] == L'/')) ||
                  (rel[0] == L'\\' && rel[1] == L'\\'));
    if (is_abs) {
        wcsncpy(g_cfg_sound_path, rel, PATH_MAX_W - 1);
        g_cfg_sound_path[PATH_MAX_W - 1] = 0;
    } else {
        wchar_t *p = rel;
        while (*p == L'\\') p++;
        swprintf(g_cfg_sound_path, PATH_MAX_W, L"%s\\%s", g_data_dir, p);
    }
}

static void load_config(void) {
    g_cfg_sound = (int)GetPrivateProfileIntW(L"toast", L"sound", 1, g_config_file);
    g_cfg_volume = (int)GetPrivateProfileIntW(L"toast", L"volume", 80, g_config_file);
    g_cfg_hold_ms = (int)GetPrivateProfileIntW(L"toast", L"hold_ms", 8000, g_config_file);
    g_cfg_fade_in_ms = (int)GetPrivateProfileIntW(L"toast", L"fade_in_ms", 3000, g_config_file);
    g_cfg_fade_out_ms = (int)GetPrivateProfileIntW(L"toast", L"fade_out_ms", 3000, g_config_file);
    g_cfg_delay_ms = (int)GetPrivateProfileIntW(L"toast", L"delay_ms", 5000, g_config_file);
    g_cfg_margin = (int)GetPrivateProfileIntW(L"toast", L"margin", 24, g_config_file);

    g_cfg_sound = g_cfg_sound ? 1 : 0;
    if (g_cfg_volume < 0) g_cfg_volume = 0;
    if (g_cfg_volume > 100) g_cfg_volume = 100;
    if (g_cfg_hold_ms < 0) g_cfg_hold_ms = 0;
    if (g_cfg_hold_ms > 60000) g_cfg_hold_ms = 60000;
    if (g_cfg_fade_in_ms < 0) g_cfg_fade_in_ms = 0;
    if (g_cfg_fade_in_ms > 15000) g_cfg_fade_in_ms = 15000;
    if (g_cfg_fade_out_ms < 0) g_cfg_fade_out_ms = 0;
    if (g_cfg_fade_out_ms > 15000) g_cfg_fade_out_ms = 15000;
    if (g_cfg_delay_ms < 0) g_cfg_delay_ms = 0;
    if (g_cfg_delay_ms > 60000) g_cfg_delay_ms = 60000;
    if (g_cfg_margin < 0) g_cfg_margin = 0;
    if (g_cfg_margin > 800) g_cfg_margin = 800;

    resolve_sound_path();
}

/* ===================== 本地化表 ===================== */
static int find_loc_index(const wchar_t *dll_name) {
    for (int i = 0; i < g_loc_count; ++i) {
        if (_wcsicmp(g_loc[i].key, dll_name) == 0) return i;
    }
    return -1;
}

static const wchar_t *lookup_display_name(const wchar_t *dll_name) {
    int idx = find_loc_index(dll_name);
    if (idx >= 0 && g_loc[idx].val[0]) return g_loc[idx].val;
    return dll_name;
}

static void load_loc_file(void) {
    g_loc_count = 0;
    wchar_t *text = read_text_file_w(g_loc_file);
    if (!text) {
        log_msg(L"[toast] loc file not found or unreadable, fallback to dll names");
        return;
    }

    wchar_t *p = text;
    if (*p == 0xFEFF) p++;

    while (*p) {
        wchar_t *line = p;
        while (*p && *p != L'\r' && *p != L'\n') p++;
        if (*p) {
            wchar_t c = *p;
            *p++ = 0;
            if (c == L'\r' && *p == L'\n') p++;
        }

        trim_inplace(line);
        if (!*line || *line == L'#' || *line == L';' || *line == L'[') continue;

        wchar_t *eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq = 0;

        wchar_t *key = line;
        wchar_t *val = eq + 1;
        trim_inplace(key);
        trim_inplace(val);

        /* 去掉值两侧成对引号 */
        size_t vn = wcslen(val);
        if (vn >= 2 && ((val[0] == L'"' && val[vn - 1] == L'"') ||
                        (val[0] == L'\'' && val[vn - 1] == L'\''))) {
            val[vn - 1] = 0;
            val++;
        }

        key = (wchar_t *)path_basename(key);
        trim_inplace(key);
        if (!*key || !*val) continue;

        int idx = find_loc_index(key);
        if (idx < 0) {
            if (g_loc_count >= MAX_TOAST_ITEMS) continue;
            idx = g_loc_count++;
            wcsncpy(g_loc[idx].key, key, LOC_KEY_MAX - 1);
            g_loc[idx].key[LOC_KEY_MAX - 1] = 0;
        }
        wcsncpy(g_loc[idx].val, val, LOC_VAL_MAX - 1);
        g_loc[idx].val[LOC_VAL_MAX - 1] = 0;
    }

    free(text);
    log_fmt(L"[toast] loc entries loaded: %d", g_loc_count);
}

/* ===================== 已加载模块枚举 ===================== */
static wchar_t (*g_loaded_modules)[MODULE_NAME_MAX] = NULL;
static int g_loaded_count = 0;

static void free_loaded_modules(void) {
    free(g_loaded_modules);
    g_loaded_modules = NULL;
    g_loaded_count = 0;
}

static void scan_loaded_modules(void) {
    free_loaded_modules();

    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                        GetCurrentProcessId());
        if (snap != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_BAD_LENGTH) break;
        Sleep(10);
    }
    if (snap == INVALID_HANDLE_VALUE) {
        log_msg(L"[toast] CreateToolhelp32Snapshot failed");
        return;
    }

    int cap = 256;
    wchar_t (*mods)[MODULE_NAME_MAX] = (wchar_t (*)[MODULE_NAME_MAX])calloc(
        (size_t)cap, sizeof(*mods));
    if (!mods) {
        CloseHandle(snap);
        return;
    }

    MODULEENTRY32W me;
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (g_loaded_count >= cap) {
                int new_cap = cap * 2;
                wchar_t (*tmp)[MODULE_NAME_MAX] =
                    (wchar_t (*)[MODULE_NAME_MAX])realloc(mods, (size_t)new_cap * sizeof(*mods));
                if (!tmp) break;
                memset(tmp + cap, 0, (size_t)(new_cap - cap) * sizeof(*mods));
                mods = tmp;
                cap = new_cap;
            }
            wcsncpy(mods[g_loaded_count], me.szModule, MODULE_NAME_MAX - 1);
            mods[g_loaded_count][MODULE_NAME_MAX - 1] = 0;
            g_loaded_count++;
        } while (Module32NextW(snap, &me));
    }

    CloseHandle(snap);
    g_loaded_modules = mods;
}

static int is_module_loaded(const wchar_t *dll_name) {
    for (int i = 0; i < g_loaded_count; ++i) {
        if (_wcsicmp(g_loaded_modules[i], dll_name) == 0) return 1;
    }
    return 0;
}

/* ===================== 收集插件列表 ===================== */
static int __cdecl toast_item_cmp(const void *a, const void *b) {
    const ToastItem *ia = (const ToastItem *)a;
    const ToastItem *ib = (const ToastItem *)b;
    return _wcsicmp(ia->dll, ib->dll);
}

static void collect_plugins(void) {
    g_item_count = 0;

    wchar_t pattern[PATH_MAX_W];
    swprintf(pattern, PATH_MAX_W, L"%s*.dll", g_plugins_dir);

    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pattern, &fd);
    if (hf == INVALID_HANDLE_VALUE) {
        log_msg(L"[toast] FindFirstFile plugins\\*.dll failed");
    } else {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (_wcsicmp(fd.cFileName, g_self_name) == 0) continue;

            if (!is_module_loaded(fd.cFileName)) {
                log_fmt(L"[toast] skip not loaded: %s", fd.cFileName);
                continue;
            }

            if (g_item_count >= MAX_TOAST_ITEMS) break;
            ToastItem *it = &g_items[g_item_count++];
            wcsncpy(it->dll, fd.cFileName, MAX_PATH - 1);
            it->dll[MAX_PATH - 1] = 0;
            wcsncpy(it->display, lookup_display_name(fd.cFileName), LOC_VAL_MAX - 1);
            it->display[LOC_VAL_MAX - 1] = 0;
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }

    if (g_item_count > 1) {
        qsort(g_items, (size_t)g_item_count, sizeof(ToastItem), toast_item_cmp);
    }

    if (g_item_count == 0) {
        wcsncpy(g_items[0].dll, L"(empty)", MAX_PATH - 1);
        wcsncpy(g_items[0].display, L"未检测到其他已加载插件", LOC_VAL_MAX - 1);
        g_item_count = 1;
    }

    log_fmt(L"[toast] loaded plugins: %d", g_item_count);
    for (int i = 0; i < g_item_count; ++i) {
        log_fmt(L"[toast]   %s => %s", g_items[i].dll, g_items[i].display);
    }
}

/* ===================== 等待游戏主窗口 ===================== */
typedef struct {
    DWORD pid;
    HWND best;
    int64_t area;
} FindWinCtx;

static BOOL CALLBACK enum_game_window_cb(HWND hwnd, LPARAM lp) {
    FindWinCtx *ctx = (FindWinCtx *)lp;
    if (!IsWindowVisible(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;

    if (GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;

    RECT rc;
    if (!GetClientRect(hwnd, &rc)) return TRUE;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 320 || h < 200) return TRUE;   /* 跳过启动小窗/隐藏窗口 */

    int64_t area = (int64_t)w * (int64_t)h;
    if (area > ctx->area) {
        ctx->area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

static HWND find_game_window(void) {
    FindWinCtx ctx;
    ctx.pid = GetCurrentProcessId();
    ctx.best = NULL;
    ctx.area = 0;
    EnumWindows(enum_game_window_cb, (LPARAM)&ctx);
    return ctx.best;
}

/* ===================== 弹窗绘制 ===================== */
typedef UINT(WINAPI *GetDpiForWindowFn)(HWND);
typedef UINT(WINAPI *GetDpiForSystemFn)(void);

static UINT get_window_dpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        if (hwnd) {
            GetDpiForWindowFn fn = (GetDpiForWindowFn)(void *)GetProcAddress(user32, "GetDpiForWindow");
            if (fn) {
                UINT dpi = fn(hwnd);
                if (dpi >= 96 && dpi <= 480) return dpi;
            }
        } else {
            GetDpiForSystemFn fn = (GetDpiForSystemFn)(void *)GetProcAddress(user32, "GetDpiForSystem");
            if (fn) {
                UINT dpi = fn();
                if (dpi >= 96 && dpi <= 480) return dpi;
            }
        }
    }
    return 96;
}

static HFONT create_toast_font(int pixel_height) {
    const wchar_t *faces[] = {L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimHei"};
    HFONT font = NULL;
    for (int i = 0; i < 3 && !font; ++i) {
        font = CreateFontW(-pixel_height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, faces[i]);
    }
    return font;
}

static void paint_toast(HWND hwnd, HDC hdc) {
    int w = g_wnd_w;
    int h = g_wnd_h;

    HDC mem = CreateCompatibleDC(hdc);
    if (!mem) return;
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    if (!bmp) {
        DeleteDC(mem);
        return;
    }
    HGDIOBJ old_bmp = SelectObject(mem, bmp);

    RECT full = {0, 0, w, h};
    HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(mem, &full, black);
    DeleteObject(black);

    HGDIOBJ old_font = NULL;
    if (g_font) old_font = SelectObject(mem, g_font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));

    for (int i = 0; i < g_item_count; ++i) {
        RECT r;
        r.left = g_pad_x;
        r.right = w - g_pad_x;
        r.top = g_pad_y + i * g_row_h;
        r.bottom = r.top + g_row_h;
        DrawTextW(mem, g_items[i].display, -1, &r,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    if (old_font) SelectObject(mem, old_font);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);

    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK toast_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_toast(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCHITTEST:
        return HTTRANSPARENT;

    case WM_TIMER: {
        if (wp != 1) break;
        ULONGLONG now = GetTickCount64();
        ULONGLONG elapsed = now - g_anim_start;
        ULONGLONG fade_in = (ULONGLONG)g_cfg_fade_in_ms;
        ULONGLONG hold = (ULONGLONG)g_cfg_hold_ms;
        ULONGLONG fade_out = (ULONGLONG)g_cfg_fade_out_ms;
        ULONGLONG total = fade_in + hold + fade_out;

        int alpha;
        if (fade_in > 0 && elapsed < fade_in) {
            alpha = (int)(elapsed * 255 / fade_in);
        } else if (elapsed < fade_in + hold) {
            alpha = 255;
        } else if (fade_out > 0 && elapsed < total) {
            alpha = 255 - (int)((elapsed - fade_in - hold) * 255 / fade_out);
        } else {
            KillTimer(hwnd, 1);
            DestroyWindow(hwnd);
            return 0;
        }

        if (alpha < 0) alpha = 0;
        if (alpha > 255) alpha = 255;
        SetLayeredWindowAttributes(hwnd, 0, (BYTE)alpha, LWA_ALPHA);
        return 0;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND create_and_show_toast(HWND game_hwnd) {
    UINT dpi = get_window_dpi(game_hwnd);
    if (dpi < 96) dpi = 96;

    int font_px = MulDiv(17, (int)dpi, 96);
    g_row_h = MulDiv(38, (int)dpi, 96);
    g_pad_x = MulDiv(18, (int)dpi, 96);
    g_pad_y = MulDiv(12, (int)dpi, 96);
    int margin = MulDiv(g_cfg_margin, (int)dpi, 96);
    int radius = MulDiv(10, (int)dpi, 96);

    g_font = create_toast_font(font_px);
    if (!g_font) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    /* 测量最大文本宽度 */
    HDC screen_dc = GetDC(NULL);
    HGDIOBJ old_font = NULL;
    if (screen_dc && g_font) old_font = SelectObject(screen_dc, g_font);

    int max_text_w = 170;
    for (int i = 0; i < g_item_count; ++i) {
        SIZE sz = {0, 0};
        if (screen_dc && GetTextExtentPoint32W(screen_dc, g_items[i].display,
                                               (int)wcslen(g_items[i].display), &sz)) {
            if (sz.cx > max_text_w) max_text_w = sz.cx;
        }
    }
    if (screen_dc && old_font) SelectObject(screen_dc, old_font);
    if (screen_dc) ReleaseDC(NULL, screen_dc);

    g_wnd_w = max_text_w + g_pad_x * 2;
    int max_w = MulDiv(640, (int)dpi, 96);
    if (g_wnd_w > max_w) g_wnd_w = max_w;
    if (g_wnd_w < MulDiv(220, (int)dpi, 96)) g_wnd_w = MulDiv(220, (int)dpi, 96);
    g_wnd_h = g_pad_y * 2 + g_item_count * g_row_h;

    int x, y;
    HMONITOR mon;
    if (game_hwnd) {
        RECT client_rc;
        GetClientRect(game_hwnd, &client_rc);
        POINT origin = {0, 0};
        ClientToScreen(game_hwnd, &origin);
        int gx = origin.x;
        int gy = origin.y;
        int gw = client_rc.right - client_rc.left;
        x = gx + gw - margin - g_wnd_w;
        y = gy + margin;
        mon = MonitorFromWindow(game_hwnd, MONITOR_DEFAULTTONEAREST);
    } else {
        /* 5 秒时游戏主窗口还没出现：先放到主显示器右上角 */
        POINT zero = {0, 0};
        mon = MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi0;
        mi0.cbSize = sizeof(mi0);
        if (mon && GetMonitorInfoW(mon, &mi0)) {
            x = mi0.rcWork.right - margin - g_wnd_w;
            y = mi0.rcWork.top + margin;
        } else {
            x = 1920 - margin - g_wnd_w;
            y = margin;
        }
        log_msg(L"[toast] game window not found at delay time, anchor to primary monitor");
    }
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        if (x + g_wnd_w > mi.rcWork.right) x = mi.rcWork.right - g_wnd_w;
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y + g_wnd_h > mi.rcWork.bottom) y = mi.rcWork.bottom - g_wnd_h;
        if (y < mi.rcWork.top) y = mi.rcWork.top;
    }

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = toast_wndproc;
    wc.hInstance = g_hinst;
    wc.lpszClassName = g_toast_class;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        g_toast_class, L"", WS_POPUP,
        x, y, g_wnd_w, g_wnd_h, NULL, NULL, g_hinst, NULL);
    if (!hwnd) {
        log_msg(L"[toast] CreateWindowEx failed");
        return NULL;
    }

    if (radius > 0) {
        HRGN rgn = CreateRoundRectRgn(0, 0, g_wnd_w + 1, g_wnd_h + 1, radius, radius);
        if (rgn) SetWindowRgn(hwnd, rgn, TRUE);
    }

    int initial_alpha = (g_cfg_fade_in_ms > 0) ? 0 : 255;
    SetLayeredWindowAttributes(hwnd, 0, (BYTE)initial_alpha, LWA_ALPHA);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, g_wnd_w, g_wnd_h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(hwnd);

    g_anim_start = GetTickCount64();
    SetTimer(hwnd, 1, 15, NULL);

    /* 渐入开始时播放音效 */
    play_toast_sound();

    log_fmt(L"[toast] shown at (%d,%d) size=%dx%d items=%d dpi=%u",
            x, y, g_wnd_w, g_wnd_h, g_item_count, dpi);
    return hwnd;
}

/* ===================== 工作线程 ===================== */
static DWORD WINAPI toast_worker(LPVOID param) {
    HINSTANCE hinst = (HINSTANCE)param;
    if (!init_paths(hinst)) return 0;
    load_config();
    load_loc_file();

    log_fmt(L"[toast] worker start, plugins_dir=%s delay_ms=%d hold_ms=%d fade_in_ms=%d fade_out_ms=%d sound=%d volume=%d",
            g_plugins_dir, g_cfg_delay_ms, g_cfg_hold_ms,
            g_cfg_fade_in_ms, g_cfg_fade_out_ms, g_cfg_sound, g_cfg_volume);

    /* 按游戏进程启动时间计时：启动后 delay_ms 毫秒弹窗 */
    wait_process_start_delay(g_cfg_delay_ms);

    HWND game_hwnd = find_game_window();  /* 可能尚未创建，此时用主显示器右上角 */
    if (game_hwnd) {
        log_msg(L"[toast] game window found at delay time");
    } else {
        log_msg(L"[toast] game window not found at delay time");
    }

    scan_loaded_modules();
    log_fmt(L"[toast] loaded modules total=%d", g_loaded_count);
    collect_plugins();

    HWND hwnd = create_and_show_toast(game_hwnd);
    if (!hwnd) {
        InterlockedExchange(&g_toast_state, 2);
        free_loaded_modules();
        if (g_font) DeleteObject(g_font);
        return 0;
    }
    {
        char msg[256];
        _snprintf(msg, sizeof(msg), "plugin toast shown, plugins=%d", g_item_count);
        msg[sizeof(msg) - 1] = 0;
        strncpy(g_toast_status_msg, msg, sizeof(g_toast_status_msg) - 1);
        g_toast_status_msg[sizeof(g_toast_status_msg) - 1] = 0;
        InterlockedExchange(&g_toast_state, 1);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    free_loaded_modules();
    if (g_font) {
        DeleteObject(g_font);
        g_font = NULL;
    }
    log_msg(L"[toast] worker exit");
    return 0;
}

/* ===================== 统一插件自检导出 ===================== */
__declspec(dllexport) int __cdecl Hoi4Plugin_GetStatus(char *buf, int cap) {
    int state = InterlockedCompareExchange(&g_toast_state, 0, 0);
    int rc = (state == 1) ? 0 : ((state == 2) ? 2 : 1);
    if (buf && cap > 0) {
        strncpy(buf, g_toast_status_msg, (size_t)cap - 1);
        buf[cap - 1] = 0;
    }
    return rc;
}

/* ===================== DLL 入口 ===================== */
BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = hinst;
        DisableThreadLibraryCalls(hinst);
        HANDLE th = CreateThread(NULL, 0, toast_worker, (LPVOID)hinst, 0, NULL);
        if (th) CloseHandle(th);
    }
    return TRUE;
}