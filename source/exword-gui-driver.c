/* EX-word 転送ツール GUI
 * 既存の exword.exe (libexword Windows移植) を子プロセスとして起動し、
 * bat版と同じコマンド列を送る薄いGUI。認証情報は data\users.dat を
 * exword.exe 側が読む (EXWORD_DATA_DIR 環境変数)。
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <commdlg.h>
#include "libwdi.h"

#define IDC_USER     1001
#define IDC_FOLDER   1002
#define IDC_BROWSE   1003
#define IDC_CHECK    1004
#define IDC_TRANSFER 1005
#define IDC_LIST     1006
#define IDC_APPID    1007
#define IDC_REMOVE   1008
#define IDC_LOG      1009
#define IDC_PROG     1010
#define IDC_STATUS   1011
#define IDC_BROWSE_ZIP 1012
#define IDC_SETUP    1013
#define IDC_DRIVER   1014
#define IDC_SU_USER  2001
#define IDC_SU_EXIST 2002
#define IDC_SU_NEW   2003
#define IDC_SU_ERASE 2004
#define IDC_SU_EXEC  2005
#define IDC_SU_CLOSE 2006
#define WM_APP_LOG   (WM_APP + 1)
#define WM_APP_DONE  (WM_APP + 2)

static HWND add_label(HWND, const wchar_t *, int, int, int);
static HWND add_edit(HWND, int, int, int, int, DWORD);
static HWND add_button(HWND, const wchar_t *, int, int, int, int, int);
static HWND g_hwnd, g_user, g_folder, g_appid, g_log, g_prog, g_status;
static HWND g_btns[8];
static volatile LONG g_running = 0;
static wchar_t g_exedir[MAX_PATH];

static void log_append(const wchar_t *text) {
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)text);
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

/* 子スレッドからUIへログ行を送る (heap確保、UI側でfree) */
static void log_post(const wchar_t *text) {
    size_t n = (wcslen(text) + 1) * sizeof(wchar_t);
    wchar_t *copy = (wchar_t *)malloc(n);
    if (copy) { memcpy(copy, text, n); PostMessageW(g_hwnd, WM_APP_LOG, 0, (LPARAM)copy); }
}

static void set_running(BOOL on, const wchar_t *status) {
    InterlockedExchange(&g_running, on ? 1 : 0);
    for (int i = 0; i < 8; i++) EnableWindow(g_btns[i], !on);
    ShowWindow(g_prog, on ? SW_SHOW : SW_HIDE);
    if (on) SendMessageW(g_prog, PBM_SETMARQUEE, TRUE, 30);
    else SendMessageW(g_prog, PBM_SETMARQUEE, FALSE, 0);
    if (status) SetWindowTextW(g_status, status);
}

/* フォルダを再帰コピー (上書き) */
static BOOL copy_tree(const wchar_t *src, const wchar_t *dst) {
    CreateDirectoryW(dst, NULL);
    wchar_t pattern[MAX_PATH];
    _snwprintf(pattern, MAX_PATH, L"%s\\*", src);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = TRUE;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        wchar_t s[MAX_PATH], d[MAX_PATH];
        _snwprintf(s, MAX_PATH, L"%s\\%s", src, fd.cFileName);
        _snwprintf(d, MAX_PATH, L"%s\\%s", dst, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copy_tree(s, d)) ok = FALSE;
        } else {
            if (!CopyFileW(s, d, FALSE)) ok = FALSE;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void delete_tree(const wchar_t *path) {
    wchar_t pattern[MAX_PATH];
    _snwprintf(pattern, MAX_PATH, L"%s\\*", path);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wchar_t p[MAX_PATH];
            _snwprintf(p, MAX_PATH, L"%s\\%s", path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(p);
            else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(path);
}

/* ---- ZIP対応 ----
 * Windows標準の tar.exe (Windows 10 1803以降に標準搭載) で一時フォルダへ
 * 展開し、diction.htm のあるアプリフォルダを探す。tar.exe が無い環境では
 * PowerShell の Expand-Archive にフォールバックする。追加ソフト不要。
 */
static BOOL is_zip_path(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
        return FALSE;
    size_t l = wcslen(path);
    return l > 4 && !_wcsicmp(path + l - 4, L".zip");
}

/* 子プロセスを隠して実行し、終了コードを返す。capture指定時は標準出力を
 * mallocしたバッファで返す (呼び出し側でfree)。失敗時 -1。 */
static int run_hidden(wchar_t *cmdline, char **capture) {
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE out_r = NULL, out_w = NULL;
    if (capture) {
        *capture = NULL;
        if (!CreatePipe(&out_r, &out_w, &sa, 0)) return -1;
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    }
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | (capture ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    if (capture) { si.hStdOutput = out_w; si.hStdError = out_w; }
    if (!CreateProcessW(NULL, cmdline, NULL, NULL, capture ? TRUE : FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        if (out_r) CloseHandle(out_r);
        if (out_w) CloseHandle(out_w);
        return -1;
    }
    if (out_w) CloseHandle(out_w);
    if (capture) {
        size_t cap = 65536, len = 0;
        char *buf = (char *)malloc(cap);
        char chunk[4096]; DWORD got;
        while (buf && ReadFile(out_r, chunk, sizeof(chunk), &got, NULL) && got) {
            if (len + got + 1 > cap) {
                cap = (len + got + 1) * 2;
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); buf = NULL; break; }
                buf = nb;
            }
            memcpy(buf + len, chunk, got); len += got;
        }
        if (buf) buf[len] = 0;
        *capture = buf;
        CloseHandle(out_r);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return (int)code;
}

/* ZIP内パスが展開先の外を指していないか (絶対パス・..・ドライブ) */
static BOOL zip_entries_safe(const char *listing) {
    const char *line = listing;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t n = eol ? (size_t)(eol - line) : strlen(line);
        while (n && (line[n-1] == '\r' || line[n-1] == ' ')) n--;
        if (n) {
            if (line[0] == '/' || line[0] == '\\') return FALSE;
            if (n >= 2 && line[1] == ':') return FALSE;
            /* パス要素としての .. を探す */
            for (size_t i = 0; i + 1 < n; i++) {
                if (line[i] == '.' && line[i+1] == '.' &&
                    (i == 0 || line[i-1] == '/' || line[i-1] == '\\') &&
                    (i + 2 == n || line[i+2] == '/' || line[i+2] == '\\'))
                    return FALSE;
            }
        }
        if (!eol) break;
        line = eol + 1;
    }
    return TRUE;
}

/* ZIPを dest フォルダへ展開する */
static BOOL extract_zip(const wchar_t *zip, const wchar_t *dest) {
    wchar_t sysdir[MAX_PATH], tar[MAX_PATH], cmd[2048];
    GetSystemDirectoryW(sysdir, MAX_PATH);
    _snwprintf(tar, MAX_PATH, L"%s\\tar.exe", sysdir);
    CreateDirectoryW(dest, NULL);
    if (GetFileAttributesW(tar) != INVALID_FILE_ATTRIBUTES) {
        /* まず中身一覧で安全確認 */
        _snwprintf(cmd, 2048, L"\"%s\" -tf \"%s\"", tar, zip);
        char *listing = NULL;
        int rc = run_hidden(cmd, &listing);
        if (rc != 0 || !listing) { free(listing); return FALSE; }
        BOOL safe = zip_entries_safe(listing);
        free(listing);
        if (!safe) return FALSE;
        _snwprintf(cmd, 2048, L"\"%s\" -xf \"%s\" -C \"%s\"", tar, zip, dest);
        return run_hidden(cmd, NULL) == 0;
    }
    /* フォールバック: PowerShell Expand-Archive (単一引用符を二重化) */
    wchar_t zq[MAX_PATH * 2], dq[MAX_PATH * 2];
    const wchar_t *srcs[2] = { zip, dest };
    wchar_t *dsts[2] = { zq, dq };
    for (int k = 0; k < 2; k++) {
        int j = 0;
        for (int i = 0; srcs[k][i] && j < MAX_PATH * 2 - 2; i++) {
            if (srcs[k][i] == L'\'') dsts[k][j++] = L'\'';
            dsts[k][j++] = srcs[k][i];
        }
        dsts[k][j] = 0;
    }
    _snwprintf(cmd, 2048,
        L"powershell.exe -NoProfile -NonInteractive -Command "
        L"\"Expand-Archive -LiteralPath '%s' -DestinationPath '%s' -Force\"",
        zq, dq);
    return run_hidden(cmd, NULL) == 0;
}

/* root以下を浅い順に探し、diction.htm のあるフォルダを返す。
 * root自体は対象外 (アプリIDがフォルダ名から分からないため)。 */
static BOOL find_app_folder(const wchar_t *root, wchar_t *out, int out_size) {
    static wchar_t queue[256][MAX_PATH];
    static int depth[256];
    int head = 0, tail = 0;
    wcsncpy(queue[tail], root, MAX_PATH - 1); depth[tail] = 0; tail++;
    while (head < tail) {
        wchar_t cur[MAX_PATH];
        wcsncpy(cur, queue[head], MAX_PATH - 1); cur[MAX_PATH - 1] = 0;
        int d = depth[head]; head++;
        if (d > 0) {
            wchar_t diction[MAX_PATH];
            _snwprintf(diction, MAX_PATH, L"%s\\diction.htm", cur);
            if (GetFileAttributesW(diction) != INVALID_FILE_ATTRIBUTES) {
                wcsncpy(out, cur, out_size - 1); out[out_size - 1] = 0;
                return TRUE;
            }
        }
        if (d >= 5) continue;
        wchar_t pattern[MAX_PATH];
        _snwprintf(pattern, MAX_PATH, L"%s\\*", cur);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") ||
                !wcscmp(fd.cFileName, L"__MACOSX")) continue;
            if (tail >= 256) break;
            _snwprintf(queue[tail], MAX_PATH, L"%s\\%s", cur, fd.cFileName);
            depth[tail] = d + 1; tail++;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return FALSE;
}

typedef struct {
    wchar_t commands[2048];   /* exword.exe へ送るコマンド列 (ASCII) */
    wchar_t done_msg[256];
    wchar_t user[128];        /* 認証に成功したら username.txt へ保存する名前 */
} Job;

/* exword.exe の出力から失敗を検知する。
 * 認証失敗でも一覧表示は通るため、終了コードや完了表示だけでは
 * 転送・削除が行われていないことに気付けない (2026-12-20 実例)。
 * 戻り値: 0=問題なし 2=認証失敗 3=その他の失敗 */
static int scan_output_for_failure(const char *out) {
    static const char *auth_markers[] = {
        "Authentication failed", "Not authenticated",
        "Invalid character in authkey", "Authkey wrong length",
        "No username specified", NULL
    };
    static const char *fail_markers[] = {
        "device not found", "Device was unplugged",
        "Internal Server Error", "Internal server error",
        "Unknown error", "Insufficient memory", NULL
    };
    if (!out) return 0;
    for (int i = 0; auth_markers[i]; i++)
        if (strstr(out, auth_markers[i])) return 2;
    for (int i = 0; fail_markers[i]; i++)
        if (strstr(out, fail_markers[i])) return 3;
    return 0;
}

static BOOL valid_username(const wchar_t *u);
static void save_username_file(const wchar_t *user);

/* exword.exe を起動してコマンドを流し、出力をログへ */
static DWORD WINAPI worker(LPVOID arg) {
    Job *job = (Job *)arg;
    wchar_t exe[MAX_PATH], datadir[MAX_PATH];
    _snwprintf(exe, MAX_PATH, L"%s\\exword.exe", g_exedir);
    _snwprintf(datadir, MAX_PATH, L"%s\\data", g_exedir);

    /* 環境変数 EXWORD_DATA_DIR を付けた環境ブロック */
    wchar_t *env = GetEnvironmentStringsW();
    size_t envlen = 0;
    if (env) { wchar_t *p = env; while (*p) { size_t l = wcslen(p) + 1; envlen += l; p += l; } }
    size_t extra = wcslen(L"EXWORD_DATA_DIR=") + wcslen(datadir) + 1;
    wchar_t *newenv = (wchar_t *)malloc((envlen + extra + 1) * sizeof(wchar_t));
    if (envlen) memcpy(newenv, env, envlen * sizeof(wchar_t));
    _snwprintf(newenv + envlen, extra + 1, L"EXWORD_DATA_DIR=%s", datadir);
    newenv[envlen + extra] = 0;
    if (env) FreeEnvironmentStringsW(env);

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE out_r, out_w, in_r, in_w;
    if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&in_r, &in_w, &sa, 0)) {
        log_post(L"パイプを作れませんでした。\r\n");
        PostMessageW(g_hwnd, WM_APP_DONE, 1, 0);
        free(newenv); free(job);
        return 1;
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = in_r; si.hStdOutput = out_w; si.hStdError = out_w;
    wchar_t cmdline[MAX_PATH + 4];
    _snwprintf(cmdline, MAX_PATH + 4, L"\"%s\"", exe);

    if (!CreateProcessW(NULL, cmdline, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                        newenv, g_exedir, &si, &pi)) {
        log_post(L"exword.exe を起動できませんでした。同じフォルダにあるか確認してください。\r\n");
        PostMessageW(g_hwnd, WM_APP_DONE, 1, 0);
        CloseHandle(out_r); CloseHandle(out_w); CloseHandle(in_r); CloseHandle(in_w);
        free(newenv); free(job);
        return 1;
    }
    CloseHandle(out_w); CloseHandle(in_r);

    /* コマンド列を書き込んで stdin を閉じる */
    char narrow[2048];
    WideCharToMultiByte(CP_ACP, 0, job->commands, -1, narrow, sizeof(narrow), NULL, NULL);
    DWORD written;
    WriteFile(in_w, narrow, (DWORD)strlen(narrow), &written, NULL);
    CloseHandle(in_w);

    /* 出力を読みながらログへ (CP932想定で変換)。
     * 失敗検知のため生出力も貯める (マーカーが塊をまたいでも拾える)。 */
    char buf[4096];
    DWORD got;
    char *all = NULL; size_t all_len = 0, all_cap = 0;
    while (ReadFile(out_r, buf, sizeof(buf) - 1, &got, NULL) && got > 0) {
        buf[got] = 0;
        if (all_len + got + 1 > all_cap) {
            size_t ncap = (all_len + got + 1) * 2 + 4096;
            char *na = (char *)realloc(all, ncap);
            if (na) { all = na; all_cap = ncap; }
        }
        if (all && all_len + got < all_cap) {
            memcpy(all + all_len, buf, got);
            all_len += got; all[all_len] = 0;
        }
        wchar_t wide[8192];
        int n = MultiByteToWideChar(932, 0, buf, (int)got, wide, 8190);
        if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, buf, (int)got, wide, 8190);
        if (n > 0) {
            wide[n] = 0;
            /* \n を \r\n にそろえる */
            wchar_t fixed[16384]; int j = 0;
            for (int i = 0; wide[i] && j < 16380; i++) {
                if (wide[i] == L'\n' && (i == 0 || wide[i-1] != L'\r')) fixed[j++] = L'\r';
                fixed[j++] = wide[i];
            }
            fixed[j] = 0;
            log_post(fixed);
        }
    }
    CloseHandle(out_r);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    int failure = scan_output_for_failure(all);
    free(all);
    if (failure == 2) {
        log_post(L"\r\n【認証に失敗しました】転送・削除は行われていません。\r\n"
                 L"認証ユーザー名が、辞書に登録した名前と合っているか確認してください。\r\n"
                 L"（一覧が表示されていても、認証が通らないと転送・削除はできません）\r\n");
        PostMessageW(g_hwnd, WM_APP_DONE, 2, 0);
    } else if (failure == 3) {
        log_post(L"\r\n【失敗しました】上の表示を確認してください。\r\n"
                 L"辞書が待ち受け画面になっているか、ケーブルがつながっているかも確認してください。\r\n");
        PostMessageW(g_hwnd, WM_APP_DONE, 3, 0);
    } else {
        /* 認証が通った名前を覚えておく。次回起動時に自動で読み込まれる。
         * 認証失敗・機器が見つからない等のときは保存しない
         * (間違った名前を次回へ持ち越さないため)。 */
        if (job->user[0] && valid_username(job->user))
            save_username_file(job->user);
        log_post(job->done_msg);
        PostMessageW(g_hwnd, WM_APP_DONE, (WPARAM)code, 0);
    }
    free(newenv); free(job);
    return 0;
}

static void start_job(const wchar_t *commands, const wchar_t *done_msg,
                      const wchar_t *status, const wchar_t *user) {
    Job *job = (Job *)calloc(1, sizeof(Job));
    wcsncpy(job->commands, commands, 2047);
    wcsncpy(job->done_msg, done_msg, 255);
    if (user) wcsncpy(job->user, user, 127);
    set_running(TRUE, status);
    HANDLE th = CreateThread(NULL, 0, worker, job, 0, NULL);
    if (th) CloseHandle(th);
    else { set_running(FALSE, L"開始できませんでした"); free(job); }
}

static void get_user(wchar_t *buf, int size) {
    GetWindowTextW(g_user, buf, size);
    /* 前後の空白を除去 */
    wchar_t *s = buf;
    while (*s == L' ' || *s == L'\t') s++;
    if (s != buf) memmove(buf, s, (wcslen(s) + 1) * sizeof(wchar_t));
    size_t l = wcslen(buf);
    while (l && (buf[l-1] == L' ' || buf[l-1] == L'\r' || buf[l-1] == L'\n')) buf[--l] = 0;
    if (!buf[0]) wcscpy(buf, L"user");
}

static BOOL confirm_waiting(const wchar_t *what) {
    wchar_t msg[512];
    _snwprintf(msg, 512,
        L"%sを行います。\r\n\r\n"
        L"EX-wordで「ライブラリー → 通信」を開き、待ち受け画面にして、"
        L"USBケーブルでつないでから「OK」を押してください。\r\n\r\n"
        L"接続のたびに待ち受けは終了します。毎回入り直してください。", what);
    return MessageBoxW(g_hwnd, msg, L"EX-word 転送ツール",
                       MB_OKCANCEL | MB_ICONINFORMATION) == IDOK;
}

/* フォルダ名(末尾)を取り出す */
static void base_name(const wchar_t *path, wchar_t *out, int size) {
    const wchar_t *p = path + wcslen(path);
    while (p > path && (p[-1] == L'\\' || p[-1] == L'/')) p--;
    const wchar_t *end = p;
    while (p > path && p[-1] != L'\\' && p[-1] != L'/') p--;
    int n = (int)(end - p);
    if (n >= size) n = size - 1;
    memcpy(out, p, n * sizeof(wchar_t));
    out[n] = 0;
}

static void do_check_or_list(BOOL is_list) {
    if (g_running) return;
    if (!confirm_waiting(is_list ? L"アプリ一覧の表示" : L"接続確認（読み取り専用）")) return;
    wchar_t user[128], cmds[2048];
    get_user(user, 128);
    _snwprintf(cmds, 2048, L"connect\ndict auth %s\ndict list remote\nexit\n", user);
    log_append(is_list ? L"\r\n=== アプリ一覧 ===\r\n" : L"\r\n=== 接続確認 ===\r\n");
    start_job(cmds,
        L"\r\n終わりました。一覧が表示されていれば、ドライバと認証は正常です。\r\n",
        is_list ? L"一覧を取得中…" : L"接続確認中…", user);
}

static void do_transfer(void) {
    if (g_running) return;
    wchar_t folder[MAX_PATH];
    GetWindowTextW(g_folder, folder, MAX_PATH);
    if (!folder[0]) {
        MessageBoxW(g_hwnd, L"転送するアプリのフォルダかZIPを選んでください。\r\n"
                    L"（フォルダ名が5文字のアプリIDで、中に diction.htm があるもの）",
                    L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
        return;
    }
    /* ZIPなら一時フォルダへ展開してアプリフォルダを探す */
    wchar_t appfolder[MAX_PATH], tmpdir[MAX_PATH] = L"";
    wcsncpy(appfolder, folder, MAX_PATH - 1); appfolder[MAX_PATH - 1] = 0;
    if (is_zip_path(folder)) {
        wchar_t tmpbase[MAX_PATH];
        GetTempPathW(MAX_PATH, tmpbase);
        _snwprintf(tmpdir, MAX_PATH, L"%sexword-gui-%lu-%lu",
                   tmpbase, GetCurrentProcessId(), GetTickCount());
        wchar_t msg[512];
        _snwprintf(msg, 512, L"\r\nZIPを展開しています: %s\r\n", folder);
        log_append(msg);
        SetWindowTextW(g_status, L"ZIPを展開中…");
        if (!extract_zip(folder, tmpdir) ||
            !find_app_folder(tmpdir, appfolder, MAX_PATH)) {
            if (tmpdir[0]) delete_tree(tmpdir);
            MessageBoxW(g_hwnd,
                L"ZIPの中にEX-word用アプリのフォルダ"
                L"（diction.htm のあるフォルダ）が見つかりませんでした。\r\n"
                L"アプリフォルダ一式が入ったZIPか確認してください。",
                L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
            SetWindowTextW(g_status, L"ZIPの展開に失敗しました。");
            return;
        }
        wchar_t found[64]; base_name(appfolder, found, 64);
        _snwprintf(msg, 512, L"アプリ %s が見つかりました。\r\n", found);
        log_append(msg);
    }
    wchar_t diction[MAX_PATH];
    _snwprintf(diction, MAX_PATH, L"%s\\diction.htm", appfolder);
    if (GetFileAttributesW(diction) == INVALID_FILE_ATTRIBUTES) {
        if (tmpdir[0]) delete_tree(tmpdir);
        MessageBoxW(g_hwnd, L"そのフォルダに diction.htm が見つかりません。\r\n"
                    L"EX-word用アプリのフォルダか、アプリ入りのZIPか確認してください。",
                    L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
        return;
    }
    wchar_t appid[64];
    base_name(appfolder, appid, 64);
    /* data\ja\APPID へコピー (bat版と同じ置き場所) */
    wchar_t dest[MAX_PATH], ja[MAX_PATH];
    _snwprintf(ja, MAX_PATH, L"%s\\data\\ja", g_exedir);
    _snwprintf(dest, MAX_PATH, L"%s\\%s", ja, appid);
    wchar_t datadir[MAX_PATH];
    _snwprintf(datadir, MAX_PATH, L"%s\\data", g_exedir);
    CreateDirectoryW(datadir, NULL);
    CreateDirectoryW(ja, NULL);
    if (GetFileAttributesW(dest) != INVALID_FILE_ATTRIBUTES) delete_tree(dest);
    BOOL copied = copy_tree(appfolder, dest);
    if (tmpdir[0]) delete_tree(tmpdir); /* 展開した一時フォルダを片付ける */
    if (!copied) {
        MessageBoxW(g_hwnd, L"アプリフォルダのコピーに失敗しました。",
                    L"EX-word 転送ツール", MB_OK | MB_ICONERROR);
        return;
    }
    wchar_t what[128];
    _snwprintf(what, 128, L"アプリ %s の転送", appid);
    if (!confirm_waiting(what)) return;
    wchar_t user[128], cmds[2048];
    get_user(user, 128);
    _snwprintf(cmds, 2048,
        L"connect\ndict auth %s\ndict remove %s\ndict install %s\ndict list remote\nexit\n",
        user, appid, appid);
    wchar_t head[256];
    _snwprintf(head, 256, L"\r\n=== 転送 %s ===\r\n", appid);
    log_append(head);
    start_job(cmds,
        L"\r\n転送が終わりました。一覧にアプリが増えていれば成功です。\r\n"
        L"辞書のライブラリーから起動できるか確認してください。\r\n",
        L"転送中…", user);
}

static void do_remove(void) {
    if (g_running) return;
    wchar_t appid[64];
    GetWindowTextW(g_appid, appid, 64);
    if (!appid[0]) { /* フォルダ欄から補う */
        wchar_t folder[MAX_PATH];
        GetWindowTextW(g_folder, folder, MAX_PATH);
        if (folder[0]) base_name(folder, appid, 64);
    }
    if (!appid[0]) {
        MessageBoxW(g_hwnd, L"削除するアプリID（5文字）を入力してください。\r\n"
                    L"「アプリ一覧」でIDを確認できます。",
                    L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
        return;
    }
    wchar_t msg[256];
    _snwprintf(msg, 256, L"辞書からアプリ %s を削除します。よろしいですか？", appid);
    if (MessageBoxW(g_hwnd, msg, L"EX-word 転送ツール",
                    MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
    wchar_t what[128];
    _snwprintf(what, 128, L"アプリ %s の削除", appid);
    if (!confirm_waiting(what)) return;
    wchar_t user[128], cmds[2048];
    get_user(user, 128);
    _snwprintf(cmds, 2048,
        L"connect\ndict auth %s\ndict remove %s\ndict list remote\nexit\n",
        user, appid);
    wchar_t head[256];
    _snwprintf(head, 256, L"\r\n=== 削除 %s ===\r\n", appid);
    log_append(head);
    start_job(cmds, L"\r\n削除が終わりました。一覧から消えていれば成功です。\r\n",
              L"削除中…", user);
}

static void do_browse(void) {
    BROWSEINFOW bi; ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = L"転送するアプリのフォルダを選んでください"
                   L"（フォルダ名がアプリID、中に diction.htm があるもの）";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path)) {
            SetWindowTextW(g_folder, path);
            wchar_t appid[64]; base_name(path, appid, 64);
            SetWindowTextW(g_appid, appid);
        }
        CoTaskMemFree(pidl);
    }
}

static void do_browse_zip(void) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW ofn; ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"ZIPファイル (*.zip)\0*.zip\0すべてのファイル (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"転送するアプリのZIPを選んでください";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        SetWindowTextW(g_folder, path);
        SetWindowTextW(g_appid, L"");
        SetWindowTextW(g_status, L"ZIPを受け取りました。「転送」を押してください。");
    }
}


/* ---- 認証セットアップ ----
 * data\users.dat が無い初回向け。
 *  (1) 既に転送したことがある人: 既存 users.dat を取り込む (削除なし)
 *  (2) 初めての人: dict reset で新規登録。辞書の追加コンテンツが
 *      全部消えるため、警告ダイアログ + ERASE 入力の2段階確認を通す。
 *      setup-auth.bat と同じ安全装置の考え方。
 */
static BOOL users_dat_exists(void) {
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%s\\data\\users.dat", g_exedir);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* data\username.txt へ書くだけ (ワーカースレッドからも呼べる) */
static void save_username_file(const wchar_t *user) {
    wchar_t datadir[MAX_PATH], path[MAX_PATH];
    _snwprintf(datadir, MAX_PATH, L"%s\\data", g_exedir);
    CreateDirectoryW(datadir, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\username.txt", datadir);
    HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, NULL,
                            CREATE_ALWAYS, 0, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        char narrow[128];
        WideCharToMultiByte(CP_ACP, 0, user, -1, narrow, sizeof(narrow),
                            NULL, NULL);
        DWORD written;
        WriteFile(hf, narrow, (DWORD)strlen(narrow), &written, NULL);
        WriteFile(hf, "\r\n", 2, &written, NULL);
        CloseHandle(hf);
    }
}

static void save_username(const wchar_t *user) {
    save_username_file(user);
    SetWindowTextW(g_user, user);
}

/* ユーザー名は英数字と - _ のみ (コマンドへそのまま入れるため) */
static BOOL valid_username(const wchar_t *u) {
    if (!u[0]) return FALSE;
    for (int i = 0; u[i]; i++) {
        wchar_t c = u[i];
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
              (c >= L'0' && c <= L'9') || c == L'-' || c == L'_'))
            return FALSE;
    }
    return TRUE;
}

static HWND g_su_hwnd, g_su_user, g_su_erase, g_su_exec;
static BOOL g_su_done = FALSE;

static void su_get_user(wchar_t *buf, int size) {
    GetWindowTextW(g_su_user, buf, size);
    wchar_t *s = buf;
    while (*s == L' ' || *s == L'\t') s++;
    if (s != buf) memmove(buf, s, (wcslen(s) + 1) * sizeof(wchar_t));
    size_t l = wcslen(buf);
    while (l && (buf[l-1] == L' ' || buf[l-1] == L'\r' || buf[l-1] == L'\n'))
        buf[--l] = 0;
    if (!buf[0]) wcscpy(buf, L"user");
}

static BOOL su_check_user(wchar_t *user, int size) {
    su_get_user(user, size);
    if (!valid_username(user)) {
        MessageBoxW(g_su_hwnd,
            L"認証ユーザー名は英数字と - _ だけで入力してください。",
            L"認証セットアップ", MB_OK | MB_ICONWARNING);
        return FALSE;
    }
    return TRUE;
}

/* 既存 users.dat の取り込み (削除なし) */
static void su_import_existing(void) {
    wchar_t user[128];
    if (!su_check_user(user, 128)) return;
    wchar_t path[MAX_PATH] = L"users.dat";
    OPENFILENAMEW ofn; ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_su_hwnd;
    ofn.lpstrFilter = L"users.dat\0users.dat\0すべてのファイル (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"既存の users.dat を選んでください";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    wchar_t datadir[MAX_PATH], dest[MAX_PATH];
    _snwprintf(datadir, MAX_PATH, L"%s\\data", g_exedir);
    _snwprintf(dest, MAX_PATH, L"%s\\users.dat", datadir);
    if (!_wcsicmp(path, dest)) {
        MessageBoxW(g_su_hwnd, L"それは既にこのツールの data フォルダにある"
                    L" users.dat です。そのまま使えます。",
                    L"認証セットアップ", MB_OK | MB_ICONINFORMATION);
        save_username(user);
        g_su_done = TRUE;
        DestroyWindow(g_su_hwnd);
        return;
    }
    if (users_dat_exists()) {
        if (MessageBoxW(g_su_hwnd,
                L"data フォルダには既に users.dat があります。\r\n"
                L"選んだファイルで上書きしますか？\r\n"
                L"（今の認証情報は失われます）",
                L"認証セットアップ",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    }
    CreateDirectoryW(datadir, NULL);
    if (!CopyFileW(path, dest, FALSE)) {
        MessageBoxW(g_su_hwnd, L"users.dat のコピーに失敗しました。",
                    L"認証セットアップ", MB_OK | MB_ICONERROR);
        return;
    }
    save_username(user);
    log_append(L"\r\n既存の users.dat を取り込みました。削除はしていません。\r\n"
               L"辞書を待ち受け画面にして「接続確認」で確かめてください。\r\n");
    MessageBoxW(g_su_hwnd,
        L"users.dat を取り込みました。\r\n"
        L"辞書を待ち受け画面にして「接続確認」を押してください。",
        L"認証セットアップ", MB_OK | MB_ICONINFORMATION);
    g_su_done = TRUE;
    DestroyWindow(g_su_hwnd);
}

/* 新規登録 第1段階: 大きな警告 */
static void su_new_stage1(void) {
    wchar_t user[128];
    if (!su_check_user(user, 128)) return;
    int r = MessageBoxW(g_su_hwnd,
        L"【警告】新規登録を行うと、EX-wordに入っている\r\n"
        L"追加辞書・追加アプリが【全部削除】されます。\r\n"
        L"（内蔵の辞書は消えません）\r\n\r\n"
        L"既にこの辞書へ転送したことがある場合は、絶対に\r\n"
        L"新規登録をしないでください。既存の users.dat を\r\n"
        L"取り込む方法を使ってください。\r\n\r\n"
        L"実行前に辞書のライブラリー一覧を確認してください。\r\n"
        L"公式CD-ROM版は1枚で1台までで、入れ直しには元の\r\n"
        L"CD-ROMと当時と同じユーザー名が要る場合があり、\r\n"
        L"ユーザー名を変えると戻せないことがあります。\r\n"
        L"中古機で前の所有者が入れたものも、CD-ROMや\r\n"
        L"データカードが手元になければ戻せないことがあります。\r\n"
        L"（データカード版はカードを挿して使う形です）\r\n\r\n"
        L"本当に、追加コンテンツが全部消えてもよいのですか？",
        L"認証セットアップ ― 追加コンテンツ全削除の警告",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (r != IDYES) return;
    /* 第2段階: ERASE 入力を有効化 */
    EnableWindow(g_su_erase, TRUE);
    EnableWindow(g_su_exec, TRUE);
    SetFocus(g_su_erase);
    MessageBoxW(g_su_hwnd,
        L"最後の確認です。\r\n"
        L"下の欄に ERASE と入力して「削除して登録を実行」を\r\n"
        L"押すと、追加コンテンツを全部削除して登録します。\r\n"
        L"やめる場合は「閉じる」を押してください。",
        L"認証セットアップ", MB_OK | MB_ICONWARNING);
}

/* 新規登録 第2段階: ERASE 確認後に実行 */
static void su_new_execute(void) {
    wchar_t user[128], erase[64];
    if (!su_check_user(user, 128)) return;
    GetWindowTextW(g_su_erase, erase, 64);
    if (_wcsicmp(erase, L"ERASE")) {
        MessageBoxW(g_su_hwnd,
            L"ERASE と入力されていないので、実行しませんでした。\r\n"
            L"何も削除されていません。",
            L"認証セットアップ", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!confirm_waiting(L"認証の新規登録（追加コンテンツの全削除を含みます）"))
        return;
    save_username(user);
    wchar_t cmds[2048];
    _snwprintf(cmds, 2048,
        L"connect\ndict reset %s\ndict auth %s\ndict list remote\nexit\n",
        user, user);
    log_append(L"\r\n=== 認証の新規登録 ===\r\n");
    g_su_done = TRUE;
    DestroyWindow(g_su_hwnd);
    start_job(cmds,
        L"\r\n登録が終わりました。「Authentication sucessful」と出ていれば成功です。\r\n"
        L"data\\users.dat があなたの鍵です。大切に保管してください。\r\n",
        L"認証を登録中…", user);
}

static LRESULT CALLBACK su_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HWND t = CreateWindowW(L"STATIC",
            L"認証情報（data\\users.dat）がまだありません。\r\n\r\n"
            L"■ すでに転送したことがある方\r\n"
            L"　既存の users.dat を取り込めば、削除なしで使えます。\r\n"
            L"　Linux版libexwordの場合: ~/.local/share/exword/users.dat\r\n"
            L"　（$XDG_DATA_HOME を設定している場合は $XDG_DATA_HOME/exword/）\r\n"
            L"　別のWindowsフォルダで使っていた場合は、その data フォルダの中です。\r\n\r\n"
            L"■ 初めての方\r\n"
            L"　新規登録をすると、辞書の追加辞書・追加アプリが全部削除されます。\r\n"
            L"　追加コンテンツが無い／消えてよい場合だけ進めてください。\r\n"
            L"　実行前に辞書のライブラリー一覧を確認してください。\r\n"
            L"　公式CD-ROM版などは、戻せないことがあります。",
            WS_CHILD | WS_VISIBLE, 12, 10, 500, 186,
            hwnd, NULL, NULL, NULL);
        (void)t;
        add_label(hwnd, L"認証ユーザー名:", 12, 204, 110);
        g_su_user = add_edit(hwnd, IDC_SU_USER, 124, 200, 140, 0);
        add_label(hwnd, L"（英数字と - _ のみ）", 272, 204, 200);
        add_button(hwnd, L"既存のusers.datを選ぶ…（削除なし）",
                   IDC_SU_EXIST, 12, 234, 300, 32);
        add_button(hwnd, L"新規に登録する（追加コンテンツ全削除）",
                   IDC_SU_NEW, 12, 274, 300, 32);
        add_label(hwnd, L"確認入力:", 12, 318, 80);
        g_su_erase = add_edit(hwnd, IDC_SU_ERASE, 94, 314, 110, 0);
        add_label(hwnd, L"（新規登録のときだけ ERASE と入力）", 212, 318, 300);
        g_su_exec = add_button(hwnd, L"削除して登録を実行",
                               IDC_SU_EXEC, 12, 348, 200, 32);
        add_button(hwnd, L"閉じる", IDC_SU_CLOSE, 412, 348, 100, 32);
        EnableWindow(g_su_erase, FALSE);
        EnableWindow(g_su_exec, FALSE);
        HWND child = GetWindow(hwnd, GW_CHILD);
        while (child) {
            SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
            child = GetWindow(child, GW_HWNDNEXT);
        }
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SU_EXIST: su_import_existing(); break;
        case IDC_SU_NEW:   su_new_stage1(); break;
        case IDC_SU_EXEC:  su_new_execute(); break;
        case IDC_SU_CLOSE: DestroyWindow(hwnd); break;
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_su_hwnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* セットアップ画面をモーダル表示する */
static void do_setup(void) {
    if (g_running || g_su_hwnd) return;
    static BOOL registered = FALSE;
    if (!registered) {
        WNDCLASSW wc; ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = su_wnd_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"ExwordGuiSetup";
        RegisterClassW(&wc);
        registered = TRUE;
    }
    g_su_done = FALSE;
    RECT r; GetWindowRect(g_hwnd, &r);
    g_su_hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ExwordGuiSetup",
        L"認証セットアップ",
        WS_POPUP | WS_CAPTION | WS_SYSMENU,
        r.left + 20, r.top + 30, 540, 426,
        g_hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_su_hwnd) return;
    wchar_t user[128];
    get_user(user, 128);
    SetWindowTextW(g_su_user, user);
    EnableWindow(g_hwnd, FALSE);
    ShowWindow(g_su_hwnd, SW_SHOW);
    UpdateWindow(g_su_hwnd);
    MSG m;
    while (g_su_hwnd && GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(g_su_hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    EnableWindow(g_hwnd, TRUE);
    SetForegroundWindow(g_hwnd);
    if (!g_su_done && !users_dat_exists())
        SetWindowTextW(g_status,
            L"認証情報がまだありません。「認証セットアップ」からどうぞ。");
}


/* ---- ドライバ設定 (libwdi / Zadigの中身) ----
 * CESG502 (07CF:6101) に WinUSB を割り当てる。Zadigで手作業していた
 * 「Install Driver」と同じ処理を、GUI内から行う。
 */
static DWORD WINAPI driver_worker(LPVOID arg) {
    (void)arg;
    log_post(L"\r\n--- ドライバ設定 ---\r\n");
    struct wdi_options_create_list cl = { TRUE, FALSE, TRUE };
    struct wdi_device_info *list = NULL, *dev = NULL;
    int r = wdi_create_list(&list, &cl);
    if (r != WDI_SUCCESS) {
        wchar_t buf[256];
        _snwprintf(buf, 256, L"機器一覧の取得に失敗しました (code %d)。\r\n", r);
        log_post(buf);
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    for (struct wdi_device_info *d = list; d; d = d->next) {
        if (d->vid == 0x07CF && d->pid == 0x6101) { dev = d; break; }
    }
    if (!dev) {
        log_post(L"EX-word (CESG502) が見つかりません。\r\n"
                 L"辞書を「ライブラリー → 通信」の待ち受け画面にして、\r\n"
                 L"USBケーブルでつないでから、もう一度押してください。\r\n");
        wdi_destroy_list(list);
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    wchar_t buf[512];
    _snwprintf(buf, 512, L"見つかりました: %hs (07CF:6101)\r\n現在のドライバ: %hs\r\n",
               dev->desc ? dev->desc : "CESG502",
               dev->driver ? dev->driver : "(なし)");
    log_post(buf);
    if (dev->driver && !_stricmp(dev->driver, "WinUSB")) {
        log_post(L"すでにWinUSBが割り当てられています。設定は不要です。\r\n"
                 L"「接続確認」へ進んでください。\r\n");
        wdi_destroy_list(list);
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strncat(path, "exword-driver", MAX_PATH - strlen(path) - 1);
    CreateDirectoryA(path, NULL);
    struct wdi_options_prepare_driver pd;
    ZeroMemory(&pd, sizeof(pd));
    pd.driver_type = WDI_WINUSB;
    pd.vendor_name = "CASIO";
    log_post(L"WinUSBドライバを準備しています…\r\n");
    r = wdi_prepare_driver(dev, path, "cesg502.inf", &pd);
    if (r != WDI_SUCCESS) {
        _snwprintf(buf, 512, L"ドライバの準備に失敗しました (code %d)。\r\n", r);
        log_post(buf);
        wdi_destroy_list(list);
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    log_post(L"インストールしています。管理者の確認が出たら「はい」を"
             L"押してください。少し時間がかかります…\r\n");
    struct wdi_options_install_driver id;
    ZeroMemory(&id, sizeof(id));
    id.hWnd = g_hwnd;
    r = wdi_install_driver(dev, path, "cesg502.inf", &id);
    if (r == WDI_SUCCESS) {
        log_post(L"ドライバ設定が完了しました。\r\n"
                 L"辞書をもう一度待ち受け画面にして、「接続確認」を"
                 L"押してください。\r\n");
    } else {
        _snwprintf(buf, 512,
            L"インストールに失敗しました (code %d)。\r\n"
            L"管理者の確認で「いいえ」を押した場合もこうなります。\r\n", r);
        log_post(buf);
    }
    wdi_destroy_list(list);
    PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

static void do_driver(void) {
    if (g_running) return;
    if (!IsUserAnAdmin()) {
        /* libwdi は管理者権限のときだけドライバに署名する。
           管理者権限で自分を開き直し、そちらで設定を続ける。 */
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(NULL, self, MAX_PATH);
        SHELLEXECUTEINFOW sei; ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.lpVerb = L"runas";
        sei.lpFile = self;
        sei.lpParameters = L"--driver-setup";
        sei.lpDirectory = g_exedir;
        sei.nShow = SW_SHOWNORMAL;
        log_append(L"\r\n--- ドライバ設定 ---\r\n"
                   L"管理者の確認画面が出たら「はい」を押してください。\r\n"
                   L"管理者権限で開き直した窓で、設定を続けます。\r\n");
        if (!ShellExecuteExW(&sei)) {
            log_append(L"管理者権限で開き直せませんでした。"
                       L"確認画面で「いいえ」を押した場合もこうなります。\r\n");
        }
        return;
    }
    int ans = MessageBoxW(g_hwnd,
        L"EX-word (CESG502) に WinUSB ドライバを割り当てます。\r\n\r\n"
        L"・最初に1回だけ必要な設定です（Zadigでの手作業と同じ処理）\r\n"
        L"・辞書の中身や追加コンテンツには影響しません\r\n"
        L"・公式ソフト（TextLoaderなど）はこのPCで使えなくなる場合があります\r\n"
        L"・元に戻す方法はREADME.txtに書いてあります\r\n\r\n"
        L"辞書を「ライブラリー → 通信」の待ち受け画面にして、\r\n"
        L"USBでつないでから進めてください。",
        L"ドライバ設定", MB_OKCANCEL | MB_ICONINFORMATION);
    if (ans != IDOK) return;
    set_running(TRUE, L"ドライバ設定中…");
    HANDLE th = CreateThread(NULL, 0, driver_worker, NULL, 0, NULL);
    if (th) CloseHandle(th);
    else set_running(FALSE, L"開始できませんでした。");
}

static HWND add_label(HWND parent, const wchar_t *text, int x, int y, int w) {
    return CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE,
                         x, y, w, 20, parent, NULL, NULL, NULL);
}
static HWND add_edit(HWND parent, int id, int x, int y, int w, DWORD style) {
    return CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | style,
        x, y, w, 24, parent, (HMENU)(INT_PTR)id, NULL, NULL);
}
static HWND add_button(HWND parent, const wchar_t *text, int id,
                       int x, int y, int w, int h) {
    return CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         x, y, w, h, parent, (HMENU)(INT_PTR)id, NULL, NULL);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        add_label(hwnd, L"認証ユーザー名:", 12, 14, 110);
        g_user = add_edit(hwnd, IDC_USER, 124, 10, 140, 0);
        add_label(hwnd, L"登録時の名前（data\\username.txt）", 272, 14, 264);

        add_label(hwnd, L"アプリ/ZIP:", 12, 48, 110);
        g_folder = add_edit(hwnd, IDC_FOLDER, 124, 44, 250, 0);
        g_btns[0] = add_button(hwnd, L"選ぶ…", IDC_BROWSE, 382, 43, 70, 26);
        g_btns[5] = add_button(hwnd, L"ZIP…", IDC_BROWSE_ZIP, 458, 43, 74, 26);
        add_label(hwnd, L"フォルダ／ZIPをこの窓へドラッグ＆ドロップでもOKです", 124, 72, 400);

        g_btns[1] = add_button(hwnd, L"接続確認", IDC_CHECK, 12, 98, 120, 34);
        g_btns[2] = add_button(hwnd, L"転送", IDC_TRANSFER, 140, 98, 120, 34);
        g_btns[3] = add_button(hwnd, L"アプリ一覧", IDC_LIST, 268, 98, 120, 34);
        g_btns[7] = add_button(hwnd, L"ドライバ設定", IDC_DRIVER, 396, 98, 136, 34);

        add_label(hwnd, L"削除するID:", 12, 146, 90);
        g_appid = add_edit(hwnd, IDC_APPID, 104, 142, 90, 0);
        g_btns[4] = add_button(hwnd, L"削除", IDC_REMOVE, 202, 141, 90, 26);
        g_btns[6] = add_button(hwnd, L"認証セットアップ…", IDC_SETUP, 304, 141, 160, 26);

        g_status = add_label(hwnd, L"準備OK。まず「接続確認」からどうぞ。", 12, 178, 520);
        g_prog = CreateWindowW(PROGRESS_CLASSW, NULL,
            WS_CHILD | PBS_MARQUEE, 12, 200, 520, 14, hwnd,
            (HMENU)(INT_PTR)IDC_PROG, NULL, NULL);
        g_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY |
            WS_VSCROLL | ES_AUTOVSCROLL,
            12, 220, 520, 220, hwnd, (HMENU)(INT_PTR)IDC_LOG, NULL, NULL);

        /* 全部に標準フォント */
        HWND child = GetWindow(hwnd, GW_CHILD);
        while (child) {
            SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
            child = GetWindow(child, GW_HWNDNEXT);
        }
        DragAcceptFiles(hwnd, TRUE);
        log_append(L"EX-word 転送ツール（GUI版）\r\n"
                   L"初回は「ドライバ設定」と、認証セットアップが"
                   L"必要です（README.txt 参照）。\r\n"
                   L"毎回、辞書を「ライブラリー → 通信」の待ち受け画面にしてから"
                   L"ボタンを押してください。\r\n");
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_BROWSE:   do_browse(); break;
        case IDC_BROWSE_ZIP: do_browse_zip(); break;
        case IDC_CHECK:    do_check_or_list(FALSE); break;
        case IDC_LIST:     do_check_or_list(TRUE); break;
        case IDC_TRANSFER: do_transfer(); break;
        case IDC_REMOVE:   do_remove(); break;
        case IDC_SETUP:    do_setup(); break;
        case IDC_DRIVER:   do_driver(); break;
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        wchar_t path[MAX_PATH];
        if (DragQueryFileW(drop, 0, path, MAX_PATH)) {
            DWORD attr = GetFileAttributesW(path);
            if (attr != INVALID_FILE_ATTRIBUTES &&
                (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                SetWindowTextW(g_folder, path);
                wchar_t appid[64]; base_name(path, appid, 64);
                SetWindowTextW(g_appid, appid);
                SetWindowTextW(g_status, L"フォルダを受け取りました。「転送」を押してください。");
            } else if (is_zip_path(path)) {
                SetWindowTextW(g_folder, path);
                SetWindowTextW(g_appid, L"");
                SetWindowTextW(g_status, L"ZIPを受け取りました。「転送」を押してください。");
            } else {
                MessageBoxW(hwnd, L"アプリのフォルダかZIPをドロップしてください。",
                            L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
            }
        }
        DragFinish(drop);
        return 0;
    }
    case WM_APP_LOG: {
        wchar_t *text = (wchar_t *)lp;
        if (text) { log_append(text); free(text); }
        return 0;
    }
    case WM_APP_DONE:
        if (wp == 2) {
            set_running(FALSE, L"認証に失敗しました。転送・削除は行われていません。");
            MessageBoxW(hwnd,
                L"認証に失敗しました。\r\n\r\n"
                L"認証ユーザー名が、辞書に登録した名前と合っているか確認してください。\r\n"
                L"転送・削除は行われていません。\r\n\r\n"
                L"（アプリ一覧は認証が通らなくても表示されることがあります）",
                L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
        } else if (wp == 3) {
            set_running(FALSE, L"失敗しました。下の表示を確認してください。");
            MessageBoxW(hwnd,
                L"処理に失敗しました。\r\n\r\n"
                L"辞書が「ライブラリー → 通信」の待ち受け画面になっているか、"
                L"USBケーブルがつながっているか確認して、もう一度お試しください。",
                L"EX-word 転送ツール", MB_OK | MB_ICONWARNING);
        } else {
            set_running(FALSE, L"終わりました。結果は下の表示を確認してください。");
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd;
    /* 自分のフォルダ */
    GetModuleFileNameW(NULL, g_exedir, MAX_PATH);
    wchar_t *slash = wcsrchr(g_exedir, L'\\');
    if (slash) *slash = 0;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&icc);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    WNDCLASSW wc; ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"ExwordGuiWindow";
    RegisterClassW(&wc);

    g_hwnd = CreateWindowW(wc.lpszClassName, L"EX-word 転送ツール",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 560, 500,
        NULL, NULL, inst, NULL);
    if (!g_hwnd) return 1;

    /* username.txt があれば読み込む */
    wchar_t userfile[MAX_PATH];
    _snwprintf(userfile, MAX_PATH, L"%s\\data\\username.txt", g_exedir);
    HANDLE hf = CreateFileW(userfile, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, 0, NULL);
    wchar_t user[128] = L"user";
    if (hf != INVALID_HANDLE_VALUE) {
        char buf[128] = {0}; DWORD got = 0;
        if (ReadFile(hf, buf, sizeof(buf) - 1, &got, NULL) && got) {
            buf[got] = 0;
            MultiByteToWideChar(CP_ACP, 0, buf, -1, user, 128);
            size_t l = wcslen(user);
            while (l && (user[l-1] == L'\r' || user[l-1] == L'\n' ||
                         user[l-1] == L' ')) user[--l] = 0;
            if (!user[0]) wcscpy(user, L"user");
        }
        CloseHandle(hf);
    }
    SetWindowTextW(g_user, user);

    /* コマンドラインでフォルダが渡されたら入れる */
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) {
        DWORD attr = GetFileAttributesW(argv[1]);
        if (attr != INVALID_FILE_ATTRIBUTES &&
            (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            SetWindowTextW(g_folder, argv[1]);
            wchar_t appid[64]; base_name(argv[1], appid, 64);
            SetWindowTextW(g_appid, appid);
        } else if (is_zip_path(argv[1])) {
            SetWindowTextW(g_folder, argv[1]);
        }
    }
    if (argv) LocalFree(argv);

    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);
    if (strstr(GetCommandLineA(), "--driver-setup")) {
        do_driver();
    } else if (!users_dat_exists()) {
        log_append(L"\r\n認証情報（data\\users.dat）が見つかりません。"
                   L"初回セットアップの画面を開きます。\r\n");
        do_setup();
    }
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CoUninitialize();
    return (int)m.wParam;
}
