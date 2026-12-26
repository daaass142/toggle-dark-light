// Toggle Dark/Light Mode -- icon in the taskbar notification area
// Dan Jackson, 2021-2024.

#define _WIN32_WINNT 0x0601
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS  // TODO: Use more secure versions
#include <windows.h>
#include <tchar.h>

#include <stdlib.h>
#include <stdio.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <io.h>

// commctrl v6 for LoadIconMetric()
#include <commctrl.h>

// Notify icons & modern IFileSaveDialog
#include <shellapi.h>
#include <shobjidl.h>

// Internet (update check)
#include <WinInet.h>

// MSC-Specific Pragmas
#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib") 	// InitCommonControlsEx(), LoadIconMetric()
#pragma comment(lib, "shell32.lib")  	// Shell_NotifyIcon(), SHCreateItemFromParsingName()
#pragma comment(lib, "advapi32.lib") 	// RegOpenKeyEx(), RegSetValueEx(), RegGetValue(), RegDeleteValue(), RegCloseKey()
#pragma comment(lib, "Version.lib")		// GetFileVersionInfoSize(), GetFileVersionInfo(), VerQueryValue()
#pragma comment(lib, "gdi32.lib")		// CreateFontIndirect()
#pragma comment(lib, "User32.lib")		// Windows
#pragma comment(lib, "ole32.lib")		// CoInitialize(), CoCreateInstance(), etc.
#pragma comment(lib, "uuid.lib")		// CLSID_FileSaveDialog, IID_IFileSaveDialog
#pragma comment(lib, "wininet.lib")		// WinInet functions
#endif

// Defines
#define COPYRIGHT_NAME "Daniel Jackson"
#define COPYRIGHT_YEAR "2021-2024"
#define TITLE TEXT("深色/浅色模式切换")
#define TITLE_SAFE TEXT("Toggle Dark-Light Mode")
#define USER_AGENT_BASE TEXT("toggle-dark-light")
#define UPDATE_URL TEXT("https://api.github.com/repos/danielgjackson/toggle-dark-light/releases?per_page=1")
#define RELEASES_URL TEXT("https://github.com/danielgjackson/toggle-dark-light/releases/latest")
#define HOT_KEY_ID		0x0000
#define WMAPP_NOTIFYCALLBACK (WM_APP + 1)
#define IDM_TOGGLE		101
#define IDM_AUTOSTART	102
#define IDM_DEBUG		103
#define IDM_ABOUT		104
#define IDM_EXIT		105
#define IDM_BINDKEY		106

#define MAX_REGISTERED_RIDS	64
#define MAX_HID_DATA_BYTES	16
#define BIND_REG_MAGIC		0x54444C4B	// 'TDLK'
#define BIND_REG_VERSION	1
#define BIND_REG_VALUE		TEXT("CustomKeyBinding")
#define BIND_DLG_CLASS		TEXT("ToggleBindKeyDlg")
#define ABOUT_DLG_CLASS		TEXT("ToggleAboutDlg")
#define MSGBOX_DLG_CLASS	TEXT("ToggleModernMsgDlg")
#define IDC_BIND_STATUS		201
#define IDC_BIND_SAVE		202
#define IDC_BIND_CLEAR		203
#define IDC_BIND_CANCEL		204
#define IDC_BIND_VENDOR_HID	205
#define IDC_ABOUT_HOME		301
#define IDC_ABOUT_UPDATE	302
#define IDC_ABOUT_OK		303

typedef enum {
	BIND_NONE = 0,
	BIND_KEYBOARD = 1,
	BIND_MOUSE = 2,
	BIND_HID = 3
} BindType;

typedef struct {
	uint32_t magic;
	uint32_t version;
	uint32_t type;				// BindType
	uint16_t vk;				// 键盘虚拟键码
	uint16_t makeCode;			// 键盘扫描码
	uint16_t keyFlags;			// RI_KEY_E0 | RI_KEY_E1
	uint16_t mouseButtonFlags;	// RI_MOUSE_*_DOWN
	uint16_t usagePage;			// HID Usage Page
	uint16_t usage;				// HID Usage
	uint32_t vendorId;			// HID Vendor ID
	uint32_t productId;			// HID Product ID
	uint32_t dataLen;			// HID 特征字节长度
	uint8_t  data[MAX_HID_DATA_BYTES];
} KeyBinding;

// Hacky global state
HINSTANCE ghInstance = NULL;
HWND ghWndMain = NULL;
UINT idMinimizeIcon = 1;
BOOL gbHasNotifyIcon = FALSE;
BOOL gbAutoStart = FALSE;
BOOL gbNotify = TRUE;
BOOL gbPortable = FALSE;
BOOL gbAllowDuplicate = FALSE;
BOOL gbSubsystemWindows = FALSE;
BOOL gbHasConsole = FALSE;
BOOL gbImmediatelyExit = FALSE;	// Quit right away (mainly for testing)
BOOL gbSetDark = FALSE;
BOOL gbSetLight = FALSE;
BOOL gbQuery = FALSE;
BOOL gbExiting = FALSE;
HANDLE ghStartEvent = NULL;		// Event for single instance
TCHAR gUserAgent[128] = USER_AGENT_BASE;
int gVersion[4] = { 0, 0, 0, 0 };

// 自定义按键绑定（基于按需注册的 Raw Input，空闲零钩子开销）
KeyBinding gKeyBinding = { 0 };
KeyBinding gPendingBinding = { 0 };
BOOL gbRecordingKey = FALSE;
BOOL gbRecordVendorHid = FALSE;
DWORD gRecordStartTick = 0;
BOOL gbKeyHeld = FALSE;
HWND ghWndBindDlg = NULL;
HWND ghBindStatus = NULL;
HWND ghWndAboutDlg = NULL;
RAWINPUTDEVICE gRegisteredRids[MAX_REGISTERED_RIDS];
UINT gRegisteredRidCount = 0;
static HBRUSH ghDarkBgBrush = NULL;
static BOOL gbSavedColorPrevalenceValid = FALSE;
static DWORD gSavedColorPrevalence = 0;

typedef struct {
	BOOL valid;
	DWORD systemLight;
	DWORD appsLight;
	DWORD colorPrevalence;
} ThemeSnapshot;

static ThemeSnapshot gLightSnapshot = { FALSE, 1, 1, 0 };
static ThemeSnapshot gDarkSnapshot = { FALSE, 0, 0, 0 };
static BOOL gbSnapshotsLoaded = FALSE;
extern HFONT hDlgFont;
int IsLight(void);
void ToggleDarkLight(BOOL notify);

// 动态启用原生 Win32 托盘右键菜单跟随系统深浅色（无需额外链接 uxtheme.lib）
static void ApplyPreferredAppMode(void)
{
	typedef int (WINAPI *PFN_SetPreferredAppMode)(int appMode);
	typedef void (WINAPI *PFN_FlushMenuThemes)(void);
	HMODULE hUx = LoadLibrary(TEXT("uxtheme.dll"));
	if (!hUx) return;
	PFN_SetPreferredAppMode pSet = (PFN_SetPreferredAppMode)(void *)GetProcAddress(hUx, MAKEINTRESOURCEA(135));
	PFN_FlushMenuThemes pFlush = (PFN_FlushMenuThemes)(void *)GetProcAddress(hUx, MAKEINTRESOURCEA(136));
	if (pSet) pSet(1);	// AllowDark
	if (pFlush) pFlush();
}

static void ApplyWindowDarkMode(HWND hwnd)
{
	typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
	typedef HRESULT (WINAPI *PFN_SetWindowTheme)(HWND, LPCWSTR, LPCWSTR);
	static PFN_DwmSetWindowAttribute sDwmSet = NULL;
	static PFN_SetWindowTheme sSetTheme = NULL;
	static BOOL sLoaded = FALSE;
	if (!sLoaded)
	{
		HMODULE hDwm = LoadLibrary(TEXT("dwmapi.dll"));
		if (hDwm) sDwmSet = (PFN_DwmSetWindowAttribute)(void *)GetProcAddress(hDwm, "DwmSetWindowAttribute");
		HMODULE hUx = LoadLibrary(TEXT("uxtheme.dll"));
		if (hUx) sSetTheme = (PFN_SetWindowTheme)(void *)GetProcAddress(hUx, "SetWindowTheme");
		sLoaded = TRUE;
	}
	if (!hwnd) return;
	BOOL isDark = (IsLight() == 0);
	if (sDwmSet)
	{
		if (FAILED(sDwmSet(hwnd, 20, &isDark, sizeof(isDark))))
		{
			sDwmSet(hwnd, 19, &isDark, sizeof(isDark));
		}
	}
	// 同步子控件（按钮等）原生深浅色视觉样式
	if (sSetTheme)
	{
		HWND hChild = GetWindow(hwnd, GW_CHILD);
		while (hChild)
		{
			TCHAR cls[32] = TEXT("");
			if (GetClassName(hChild, cls, 32) > 0 && _tcsicmp(cls, TEXT("Button")) == 0)
			{
				sSetTheme(hChild, isDark ? L"DarkMode_Explorer" : L"Explorer", NULL);
			}
			hChild = GetWindow(hChild, GW_HWNDNEXT);
		}
	}
	SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static HBRUSH GetDarkBgBrush(void)
{
	if (!ghDarkBgBrush) ghDarkBgBrush = CreateSolidBrush(RGB(32, 32, 32));
	return ghDarkBgBrush;
}

static void ReleaseDarkBgBrush(void)
{
	if (ghDarkBgBrush)
	{
		DeleteObject(ghDarkBgBrush);
		ghDarkBgBrush = NULL;
	}
}

// 归还空闲物理内存页给系统（仅在启动完成、弹窗关闭、广播完成等低频时机调用）
static void TrimProcessMemory(void)
{
	SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

NOTIFYICONDATA nid = {0};

// Redirect standard I/O to a console
static BOOL RedirectIOToConsole(BOOL tryAttach, BOOL createIfRequired)
{
	BOOL hasConsole = FALSE;
	if (tryAttach && AttachConsole(ATTACH_PARENT_PROCESS))
	{
		hasConsole = TRUE;
	}
	if (createIfRequired && !hasConsole)
	{
		AllocConsole();
		AttachConsole(GetCurrentProcessId());
		hasConsole = TRUE;
	}
	if (hasConsole)
	{
		freopen("CONIN$", "r", stdin);
		freopen("CONOUT$", "w", stdout);
		freopen("CONOUT$", "w", stderr);
	}
	return hasConsole;
}

int HttpGet(const TCHAR *url, const TCHAR *headers, char **response, size_t *responseSize)
{
	// Initialize WinInet
	HINTERNET hInternet = InternetOpen(gUserAgent, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
	if (hInternet == NULL)
	{
		_ftprintf(stderr, TEXT("GET: InternetOpen() failed (%d)\n"), GetLastError());
		return -1;
	}

	// Open the URL
	HINTERNET hResource = InternetOpenUrl(hInternet, url, headers, (DWORD)-1, INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_AUTH | INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_CACHE_WRITE, (DWORD_PTR)NULL);
	if (hResource == NULL)
	{
		_ftprintf(stderr, TEXT("GET: InternetOpenUrl() failed (%d)\n"), GetLastError());
		InternetCloseHandle(hInternet);
		return -1;
	}

	// Read response
	char *buffer = NULL;
	size_t bufferSize = 0, bufferCapacity = 0;
	DWORD bytesRead;
	do
	{
		const size_t chunkSize = 4096;
		if (bufferSize + chunkSize > bufferCapacity) {
			bufferCapacity += chunkSize;
			buffer = (char *)realloc(buffer, bufferCapacity + 1);	// null terminated for easier handling of string responses
			if (buffer == NULL)
			{
				_ftprintf(stderr, TEXT("GET: Memory allocation failed\n"));
				InternetCloseHandle(hResource);
				InternetCloseHandle(hInternet);
				return -1;
			}
		}
		bytesRead = 0;
		if (!InternetReadFile(hResource, (LPVOID)(buffer + bufferSize), bufferCapacity - bufferSize, &bytesRead))
		{
			_ftprintf(stderr, TEXT("GET: InternetReadFile() failed (%d)\n"), GetLastError());
			free(buffer);
			InternetCloseHandle(hResource);
			InternetCloseHandle(hInternet);
			return -1;
		}
		bufferSize += bytesRead;
	} while (bytesRead > 0);
	buffer[bufferSize] = '\0';
	//_ftprintf(stderr, TEXT("GET: InternetReadFile() total read: %u\n"), (unsigned int)bufferSize);

	// Clean up
	InternetCloseHandle(hResource);
	InternetCloseHandle(hInternet);

	// Assign return values
	if (response)
	{
		*response = buffer;
	} else {
		free(buffer);
	}
	if (responseSize)
	{
		*responseSize = bufferSize;
	}
	return 0;
}

bool FindOnlineVersion(char *version, size_t versionSize)
{
	sprintf(version, "");

	// Check for updates
	const TCHAR *url = UPDATE_URL;
	const TCHAR *headers = NULL;  // TEXT("Accept: application/json");
	char *response = NULL;
	size_t responseSize = 0;
	int result = HttpGet(url, headers, &response, &responseSize);
	if (result < 0)
	{
		_ftprintf(stderr, TEXT("FindOnlineVersion() failed: %d\n"), result);
		return false;
	}
	if (responseSize < 2 || response[0] != '[' || response[1] != '{')
	{
		_ftprintf(stderr, TEXT("FindOnlineVersion() failed: unexpected response\n"));
		free(response);
		return false;
	}

	// Dump response
	//_ftprintf(stderr, TEXT("---\n%S\n---\n"), response);

	// Hackily Locate tag_name ("tag_name":"1.0.##")
	const char *prefix = "\"tag_name\":\"";
	const char *suffix = "\"";
	bool located = false;
	char *tagStart = strstr(response, prefix);
	if (tagStart)
	{
		tagStart += strlen(prefix);
		char *tagEnd = strstr(tagStart, suffix);
		if (tagEnd)
		{
			// Copy version string
			size_t tagLength = tagEnd - tagStart;
			if (tagLength < versionSize - 1)
			{
				memcpy(version, tagStart, tagLength);
				version[tagLength] = '\0';
				located = true;
			}
		}
	}

	if (!located)
	{
		_ftprintf(stderr, TEXT("FindOnlineVersion() failed: tag_name not found in response\n"));
		free(response);
		return false;
	}

	//_ftprintf(stderr, TEXT("FindOnlineVersion() found version: %s\n"), version);
	return true;
}

const char *CheckForUpdatedVersion() {
	char currentVersion[32] = {0};
	sprintf(currentVersion, "%u.%u.%u", (unsigned int)gVersion[0], (unsigned int)gVersion[1], (unsigned int)gVersion[2]);

	_ftprintf(stderr, TEXT("UPDATE: Inline version update check... (current=%S)\n"), currentVersion);

	// Caution: static buffer
	static char onlineVersion[32] = {0};
	if (!FindOnlineVersion(onlineVersion, sizeof(onlineVersion) / sizeof(onlineVersion[0])))
	{
		_ftprintf(stderr, TEXT("UPDATE: Online version check failed.\n"));
		return NULL;
	}
	else
	{
		_ftprintf(stderr, TEXT("UPDATE: Online version: %S\n"), onlineVersion);
		if (strcmp(currentVersion, onlineVersion) != 0)
		{
			_ftprintf(stderr, TEXT("UPDATE: A newer version is available online.\n"));
			return onlineVersion;
		}
		else
		{
			// Online version is the same as the current version
			sprintf(onlineVersion, "");
			return onlineVersion;
		}
	}
	return NULL;
}

/*
TODO: Check for updates: only in non-portable mode, at start-up, if auto-update enabled, 
if "last fetch attempt" time (from registry) is at least one day ago, store "last fetch attempt" time and 
spawn thread to attempt to fetch `https://api.github.com/repos/danielgjackson/toggle-dark-light/releases?per_page=1`, 
take online version as `[0].tag_name`.  If successfully parsed online version, if different to "last prompted version" 
(from registry) and different to current software version information then prompt user with new version number and to 
visit releases page, and store as "last prompted version".
*/
static int ShowModernMessageDialog(HWND hwndParent, const TCHAR *title, const TCHAR *message, BOOL showCancel);

// (From About dialog) Immediately check the online version, and prompt the user as necessary.
void QueryUpdate()
{
	char currentVersion[32] = {0};
	sprintf(currentVersion, "%u.%u.%u", (unsigned int)gVersion[0], (unsigned int)gVersion[1], (unsigned int)gVersion[2]);

	// Caution: blocking online check for new version
	HCURSOR hPreviousCursor = SetCursor(LoadCursor(NULL, IDC_WAIT));
	const char *updatedVersion = CheckForUpdatedVersion();
	SetCursor(hPreviousCursor);

	if (updatedVersion != NULL && updatedVersion[0] == '\0')
	{
		ShowModernMessageDialog(ghWndAboutDlg ? ghWndAboutDlg : ghWndMain, TEXT("检查更新"), TEXT("您使用的已是最新版本。"), FALSE);
	}
	else if (updatedVersion == NULL)
	{
		int result = ShowModernMessageDialog(ghWndAboutDlg ? ghWndAboutDlg : ghWndMain, TEXT("检查更新"), TEXT("无法检查更新，是否访问发布页面？"), TRUE);
		if (result == IDOK)
		{
			ShellExecute(ghWndMain, TEXT("open"), RELEASES_URL, NULL, NULL, SW_SHOW);
		}
	}
	else
	{
		TCHAR szMessage[256] = TEXT("");
		_sntprintf(szMessage, sizeof(szMessage) / sizeof(szMessage[0]), TEXT("当前版本为 %S，发现新版本：%S\r\n是否访问发布页面？"), currentVersion, updatedVersion);
		int result = ShowModernMessageDialog(ghWndAboutDlg ? ghWndAboutDlg : ghWndMain, TEXT("检查更新"), szMessage, TRUE);
		if (result == IDOK)
		{
			ShellExecute(ghWndMain, TEXT("open"), RELEASES_URL, NULL, NULL, SW_SHOW);
		}
	}
}

void DeleteNotificationIcon(void)
{
	if (gbHasNotifyIcon)
	{
		nid.uFlags = 0;
		memset(&nid.guidItem, 0, sizeof(nid.guidItem));
		nid.uID = idMinimizeIcon;
		Shell_NotifyIcon(NIM_DELETE, &nid);
		gbHasNotifyIcon = FALSE;
	}
}

BOOL AddNotificationIcon(HWND hwnd)
{
	DeleteNotificationIcon();
	
	memset(&nid, 0, sizeof(nid));
	nid.cbSize = sizeof(nid);
	nid.hWnd = hwnd;
	nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
	nid.uFlags |= NIS_HIDDEN;
	nid.dwStateMask = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
	if (gbNotify)
	{
		nid.uFlags |= NIF_INFO | NIF_REALTIME;
		_tcscpy(nid.szInfoTitle, TITLE);
		_tcscpy(nid.szInfo, TEXT("已在系统托盘中运行。"));
		nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
		nid.hBalloonIcon = LoadIcon(ghInstance, TEXT("MAINICON"));
		nid.dwInfoFlags |= NIIF_LARGE_ICON | NIIF_USER;
	}
	memset(&nid.guidItem, 0, sizeof(nid.guidItem));
	nid.uID = idMinimizeIcon;
	nid.uCallbackMessage = WMAPP_NOTIFYCALLBACK;
	nid.hIcon = NULL;
	LoadIconMetric(ghInstance, L"MAINICON", LIM_SMALL, &nid.hIcon);	// MAKEINTRESOURCE(IDI_APPLICATION)
	_tcscpy(nid.szTip, TITLE);
	Shell_NotifyIcon(NIM_ADD, &nid);
	nid.uVersion = NOTIFYICON_VERSION_4;
	Shell_NotifyIcon(NIM_SETVERSION, &nid);
	gbHasNotifyIcon = TRUE;
	return gbHasNotifyIcon;
}

BOOL Notify(TCHAR *message)
{
	if (!gbHasNotifyIcon) return FALSE;
	nid.uFlags |= NIF_INFO | NIF_REALTIME;
	_tcscpy(nid.szInfoTitle, TITLE);
	_tcscpy(nid.szInfo, message);
	nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
	nid.hBalloonIcon = LoadIcon(ghInstance, TEXT("MAINICON"));
	nid.dwInfoFlags |= NIIF_LARGE_ICON | NIIF_USER;
	Shell_NotifyIcon(NIM_MODIFY, &nid);
	return TRUE;
}

static BOOL GetUserExePath(TCHAR *outPath, size_t outLen);
static BOOL ReplaceExistingInstance(HWND hSelf);

bool AutoStart(bool change, bool startup)
{
	bool retVal = false;
	HKEY hKeyMain = HKEY_CURRENT_USER;
	TCHAR *subKey = TEXT("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
	TCHAR *value = TITLE_SAFE;

	TCHAR szTargetFileName[MAX_PATH] = TEXT("");
	if (!GetUserExePath(szTargetFileName, sizeof(szTargetFileName) / sizeof(szTargetFileName[0])))
	{
		GetModuleFileName(NULL, szTargetFileName, sizeof(szTargetFileName) / sizeof(szTargetFileName[0]));
	}

	TCHAR szQuotedFileName[MAX_PATH + 2];
	_sntprintf(szQuotedFileName, sizeof(szQuotedFileName) / sizeof(szQuotedFileName[0]), TEXT("\"%Ts\""), szTargetFileName);

	TCHAR szAutoStartValue[MAX_PATH + 32];
	_sntprintf(szAutoStartValue, sizeof(szAutoStartValue) / sizeof(szAutoStartValue[0]), TEXT("%Ts /AUTOSTART"), szQuotedFileName);

	if (change)
	{
		// Set the key
		HKEY hKey = NULL;
		LSTATUS lErrorCode = RegOpenKeyEx(hKeyMain, subKey, 0, KEY_SET_VALUE, &hKey);
		if (lErrorCode == ERROR_SUCCESS)
		{
			if (startup)
			{
				// Setting to auto-start
				lErrorCode = RegSetValueEx(hKey, value, 0, REG_SZ, (const BYTE *)szAutoStartValue, (DWORD)((_tcslen(szAutoStartValue) + 1) * sizeof(TCHAR)));
				if (lErrorCode == ERROR_SUCCESS)
				{
					retVal = true;
				}
			}
			else
			{
				// Setting to not auto-start
				lErrorCode = RegDeleteValue(hKey, value);
				if (lErrorCode == ERROR_SUCCESS)
				{
					retVal = true;
				}
			}
			RegCloseKey(hKey);
		}
	}
	else
	{
		// Query that the key is set and has the correct value prefix
		TCHAR szData[MAX_PATH];
		DWORD cbData = sizeof(szData);
		LSTATUS lErrorCode = RegGetValue(hKeyMain, subKey, value, RRF_RT_REG_SZ, NULL, &szData, &cbData);
		if (lErrorCode == ERROR_SUCCESS && _tcsncmp(szData, szQuotedFileName, _tcslen(szQuotedFileName)) == 0) {
			retVal = true;
		}
	}
	return retVal;
}


// ======================== 自定义按键绑定（Raw Input） ========================

static void FormatHexBytes(const BYTE *data, UINT len, TCHAR *buf, size_t bufLen);

static BOOL GetUserConfigDir(TCHAR *outDir, size_t outLen)
{
	if (!outDir || outLen < 32) return FALSE;

	TCHAR baseDir[MAX_PATH] = TEXT("");
	DWORD len = GetEnvironmentVariable(TEXT("USERPROFILE"), baseDir, MAX_PATH);
	if (len == 0 || len >= MAX_PATH)
	{
		len = GetEnvironmentVariable(TEXT("APPDATA"), baseDir, MAX_PATH);
		if (len == 0 || len >= MAX_PATH) return FALSE;
	}

	while (len > 0 && baseDir[len - 1] == TEXT('\\'))
	{
		baseDir[--len] = TEXT('\0');
	}

	int dirWritten = _sntprintf(outDir, outLen, TEXT("%s\\.toggle-dark-light"), baseDir);
	if (dirWritten < 0 || (size_t)dirWritten >= outLen) return FALSE;
	outDir[outLen - 1] = TEXT('\0');

	if (!CreateDirectory(outDir, NULL))
	{
		DWORD err = GetLastError();
		if (err != ERROR_ALREADY_EXISTS) return FALSE;
	}
	return TRUE;
}

static BOOL GetUserExePath(TCHAR *outPath, size_t outLen)
{
	TCHAR configDir[MAX_PATH] = TEXT("");
	if (!GetUserConfigDir(configDir, sizeof(configDir) / sizeof(configDir[0]))) return FALSE;
	int written = _sntprintf(outPath, outLen, TEXT("%s\\toggle.exe"), configDir);
	if (written < 0 || (size_t)written >= outLen) return FALSE;
	outPath[outLen - 1] = TEXT('\0');
	return TRUE;
}

static BOOL GetConfigIniPath(TCHAR *outPath, size_t outLen)
{
	TCHAR configDir[MAX_PATH] = TEXT("");
	if (!GetUserConfigDir(configDir, sizeof(configDir) / sizeof(configDir[0]))) return FALSE;
	int fileWritten = _sntprintf(outPath, outLen, TEXT("%s\\toggle.ini"), configDir);
	if (fileWritten < 0 || (size_t)fileWritten >= outLen) return FALSE;
	outPath[outLen - 1] = TEXT('\0');
	return TRUE;
}

// 如果开机自启注册表项已存在，则同步更新为最新的用户目录固定路径
static void SyncAutoStartIfEnabled(void)
{
	HKEY hKey = NULL;
	const TCHAR *subKey = TEXT("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
	const TCHAR *value = TITLE_SAFE;
	TCHAR existing[MAX_PATH + 64] = TEXT("");
	DWORD cbExisting = sizeof(existing);
	if (RegGetValue(HKEY_CURRENT_USER, subKey, value, RRF_RT_REG_SZ, NULL, existing, &cbExisting) == ERROR_SUCCESS)
	{
		if (RegOpenKeyEx(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
		{
			TCHAR targetExe[MAX_PATH] = TEXT("");
			if (GetUserExePath(targetExe, sizeof(targetExe) / sizeof(targetExe[0])))
			{
				TCHAR autoStartVal[MAX_PATH + 32] = TEXT("");
				_sntprintf(autoStartVal, sizeof(autoStartVal) / sizeof(autoStartVal[0]), TEXT("\"%s\" /AUTOSTART"), targetExe);
				RegSetValueEx(hKey, value, 0, REG_SZ, (const BYTE *)autoStartVal, (DWORD)((_tcslen(autoStartVal) + 1) * sizeof(TCHAR)));
			}
			RegCloseKey(hKey);
		}
	}
}

// 方案 B：从任意位置打开新版 toggle.exe 时，自动结束旧实例、覆盖用户目录副本并无缝移交运行
static BOOL TryInstallAndHandoffToUserDir(const TCHAR *currentExe)
{
	TCHAR targetExe[MAX_PATH] = TEXT("");
	if (!GetUserExePath(targetExe, sizeof(targetExe) / sizeof(targetExe[0])))
	{
		return FALSE;
	}

	TCHAR fullCurrent[MAX_PATH] = TEXT("");
	TCHAR fullTarget[MAX_PATH] = TEXT("");
	if (!GetFullPathName(currentExe, MAX_PATH, fullCurrent, NULL) ||
		!GetFullPathName(targetExe, MAX_PATH, fullTarget, NULL))
	{
		return FALSE;
	}

	// 已经在用户目录里运行，直接正常启动
	if (_tcsicmp(fullCurrent, fullTarget) == 0)
	{
		return FALSE;
	}

	_tprintf(TEXT("INSTALL: 正在同步到用户目录 %s...\n"), fullTarget);

	// 先结束正在运行的旧实例，释放用户目录 toggle.exe 的文件锁
	ReplaceExistingInstance(NULL);

	// 复制覆盖（短暂重试，避开进程退出瞬间句柄未完全释放的竞态）
	BOOL copied = FALSE;
	for (int attempt = 0; attempt < 15; attempt++)
	{
		if (CopyFile(fullCurrent, fullTarget, FALSE))
		{
			copied = TRUE;
			break;
		}
		Sleep(100);
	}
	if (!copied)
	{
		_ftprintf(stderr, TEXT("WARNING: 复制到用户目录失败 (%lu)，继续在当前路径运行。\n"), (unsigned long)GetLastError());
		return FALSE;
	}

	// 若用户此前已开启开机自启，自动修正为指向用户目录副本
	SyncAutoStartIfEnabled();

	// 构造移交命令行，附加 /FROM_HANDOFF 避免任何循环
	TCHAR cmdLine[MAX_PATH + 96] = TEXT("");
	_sntprintf(cmdLine, sizeof(cmdLine) / sizeof(cmdLine[0]), TEXT("\"%s\" /FROM_HANDOFF%s%s"),
		fullTarget,
		gbAutoStart ? TEXT(" /AUTOSTART") : TEXT(""),
		gbNotify ? TEXT("") : TEXT(" /NONOTIFY"));

	STARTUPINFO si = { 0 };
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = { 0 };
	if (CreateProcess(fullTarget, cmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
	{
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		_tprintf(TEXT("INSTALL: 已移交用户目录实例运行，当前临时进程退出。\n"));
		return TRUE;
	}

	_ftprintf(stderr, TEXT("WARNING: 启动用户目录实例失败 (%lu)，继续在当前路径运行。\n"), (unsigned long)GetLastError());
	return FALSE;
}

static UINT ParseHexBytes(const TCHAR *hexStr, BYTE *out, UINT maxLen)
{
	if (!hexStr || !out || maxLen == 0) return 0;
	UINT count = 0;
	const TCHAR *p = hexStr;
	while (*p && count < maxLen)
	{
		while (*p == TEXT(' ') || *p == TEXT('\t')) p++;
		if (!*p) break;
		TCHAR *end = NULL;
		unsigned long val = _tcstoul(p, &end, 16);
		if (end == p) break;
		out[count++] = (BYTE)(val & 0xFF);
		p = end;
	}
	return count;
}

static BOOL WriteIniUInt(const TCHAR *iniPath, const TCHAR *section, const TCHAR *key, unsigned int val)
{
	TCHAR buf[32];
	_sntprintf(buf, sizeof(buf) / sizeof(buf[0]), TEXT("%u"), val);
	return WritePrivateProfileString(section, key, buf, iniPath);
}

static void SanitizeThemeSnapshot(BOOL isLightSide, ThemeSnapshot *snap)
{
	if (!snap) return;
	// 铁律 1：浅色侧应用必为 1，深色侧应用必为 0，杜绝两份快照撞车导致按键失效
	snap->appsLight = isLightSide ? 1U : 0U;
	snap->systemLight = snap->systemLight ? 1U : 0U;
	snap->colorPrevalence = snap->colorPrevalence ? 1U : 0U;
	// 铁律 2：深色侧任务栏必须为 0，防止浅色状态污染深色快照
	if (!isLightSide)
	{
		snap->systemLight = 0U;
	}
	// 铁律 3：Windows 10/11 浅色任务栏不支持显示主题色，强制置 0，杜绝把浅色当成主题色
	if (snap->systemLight == 1U)
	{
		snap->colorPrevalence = 0U;
	}
}

static void LoadThemeSnapshots(void)
{
	if (gbSnapshotsLoaded) return;
	gbSnapshotsLoaded = TRUE;

	TCHAR iniPath[MAX_PATH] = TEXT("");
	if (GetConfigIniPath(iniPath, sizeof(iniPath) / sizeof(iniPath[0])))
	{
		// 升级版本号：自动作废旧版本可能已污染的脏快照
		int themeVer = GetPrivateProfileInt(TEXT("Theme"), TEXT("ThemeVersion"), 0, iniPath);
		if (themeVer != 2)
		{
			gLightSnapshot.valid = FALSE;
			gLightSnapshot.systemLight = 1;
			gLightSnapshot.appsLight = 1;
			gLightSnapshot.colorPrevalence = 0;

			gDarkSnapshot.valid = FALSE;
			gDarkSnapshot.systemLight = 0;
			gDarkSnapshot.appsLight = 0;
			gDarkSnapshot.colorPrevalence = 0;

			WriteIniUInt(iniPath, TEXT("Theme"), TEXT("ThemeVersion"), 2);
			return;
		}

		int lSys = GetPrivateProfileInt(TEXT("Theme"), TEXT("LightSystem"), -1, iniPath);
		int lApps = GetPrivateProfileInt(TEXT("Theme"), TEXT("LightApps"), -1, iniPath);
		int lPrev = GetPrivateProfileInt(TEXT("Theme"), TEXT("LightColorPrevalence"), -1, iniPath);
		if ((lSys == 0 || lSys == 1) && (lApps == 0 || lApps == 1) && (lPrev == 0 || lPrev == 1))
		{
			gLightSnapshot.valid = TRUE;
			gLightSnapshot.systemLight = (DWORD)lSys;
			gLightSnapshot.appsLight = (DWORD)lApps;
			gLightSnapshot.colorPrevalence = (DWORD)lPrev;
			SanitizeThemeSnapshot(TRUE, &gLightSnapshot);
		}

		int dSys = GetPrivateProfileInt(TEXT("Theme"), TEXT("DarkSystem"), -1, iniPath);
		int dApps = GetPrivateProfileInt(TEXT("Theme"), TEXT("DarkApps"), -1, iniPath);
		int dPrev = GetPrivateProfileInt(TEXT("Theme"), TEXT("DarkColorPrevalence"), -1, iniPath);
		if ((dSys == 0 || dSys == 1) && (dApps == 0 || dApps == 1) && (dPrev == 0 || dPrev == 1))
		{
			gDarkSnapshot.valid = TRUE;
			gDarkSnapshot.systemLight = (DWORD)dSys;
			gDarkSnapshot.appsLight = (DWORD)dApps;
			gDarkSnapshot.colorPrevalence = (DWORD)dPrev;
			SanitizeThemeSnapshot(FALSE, &gDarkSnapshot);
		}
	}
}

static void SaveThemeSnapshot(BOOL isLightSide, const ThemeSnapshot *snap)
{
	if (!snap) return;
	TCHAR iniPath[MAX_PATH] = TEXT("");
	if (!GetConfigIniPath(iniPath, sizeof(iniPath) / sizeof(iniPath[0]))) return;

	ThemeSnapshot clean = *snap;
	SanitizeThemeSnapshot(isLightSide, &clean);
	WriteIniUInt(iniPath, TEXT("Theme"), TEXT("ThemeVersion"), 2);

	if (isLightSide)
	{
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("LightSystem"), (unsigned int)clean.systemLight);
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("LightApps"), (unsigned int)clean.appsLight);
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("LightColorPrevalence"), (unsigned int)clean.colorPrevalence);
	}
	else
	{
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("DarkSystem"), (unsigned int)clean.systemLight);
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("DarkApps"), (unsigned int)clean.appsLight);
		WriteIniUInt(iniPath, TEXT("Theme"), TEXT("DarkColorPrevalence"), (unsigned int)clean.colorPrevalence);
	}
}

static void LoadKeyBinding(void)
{
	memset(&gKeyBinding, 0, sizeof(gKeyBinding));

	// 优先从用户目录 %USERPROFILE%\.toggle-dark-light\toggle.ini 加载
	TCHAR iniPath[MAX_PATH] = TEXT("");
	if (GetConfigIniPath(iniPath, sizeof(iniPath) / sizeof(iniPath[0])))
	{
		UINT type = (UINT)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("Type"), 0, iniPath);
		if (type > BIND_NONE && type <= BIND_HID)
		{
			gKeyBinding.magic = BIND_REG_MAGIC;
			gKeyBinding.version = BIND_REG_VERSION;
			gKeyBinding.type = type;
			gKeyBinding.vk = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("VK"), 0, iniPath);
			gKeyBinding.makeCode = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("MakeCode"), 0, iniPath);
			gKeyBinding.keyFlags = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("KeyFlags"), 0, iniPath);
			gKeyBinding.mouseButtonFlags = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("MouseButtonFlags"), 0, iniPath);
			gKeyBinding.usagePage = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("UsagePage"), 0, iniPath);
			gKeyBinding.usage = (uint16_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("Usage"), 0, iniPath);
			gKeyBinding.vendorId = (uint32_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("VendorId"), 0, iniPath);
			gKeyBinding.productId = (uint32_t)GetPrivateProfileInt(TEXT("KeyBinding"), TEXT("ProductId"), 0, iniPath);

			TCHAR hexBuf[MAX_HID_DATA_BYTES * 4 + 8] = TEXT("");
			GetPrivateProfileString(TEXT("KeyBinding"), TEXT("Data"), TEXT(""), hexBuf, (DWORD)(sizeof(hexBuf) / sizeof(hexBuf[0])), iniPath);
			gKeyBinding.dataLen = ParseHexBytes(hexBuf, gKeyBinding.data, MAX_HID_DATA_BYTES);
			return;
		}
		if (GetFileAttributes(iniPath) != INVALID_FILE_ATTRIBUTES)
		{
			// ini 文件已存在但 Type=0，说明用户已显式清除绑定
			return;
		}
	}

	// 若用户目录无 toggle.ini，则兼容读取旧版注册表配置
	if (gbPortable) return;

	HKEY hKeyMain = HKEY_CURRENT_USER;
	const TCHAR *subKey = TEXT("SOFTWARE\\danielgjackson\\" TITLE_SAFE);
	KeyBinding loaded = { 0 };
	DWORD cbData = sizeof(loaded);
	DWORD dwType = 0;
	LSTATUS status = RegGetValue(hKeyMain, subKey, BIND_REG_VALUE, RRF_RT_REG_BINARY, &dwType, &loaded, &cbData);
	if (status == ERROR_SUCCESS &&
		cbData == sizeof(KeyBinding) &&
		loaded.magic == BIND_REG_MAGIC &&
		loaded.version == BIND_REG_VERSION &&
		loaded.type <= BIND_HID)
	{
		if (loaded.dataLen > MAX_HID_DATA_BYTES) loaded.dataLen = MAX_HID_DATA_BYTES;
		gKeyBinding = loaded;
	}
}

static void SaveKeyBinding(const KeyBinding *binding)
{
	// 优先写入用户目录 toggle.ini；只有不可写时才回退到注册表
	TCHAR iniPath[MAX_PATH] = TEXT("");
	if (GetConfigIniPath(iniPath, sizeof(iniPath) / sizeof(iniPath[0])))
	{
		BOOL ok = TRUE;
		if (binding && binding->type != BIND_NONE)
		{
			TCHAR hexBuf[MAX_HID_DATA_BYTES * 3 + 4] = TEXT("");
			FormatHexBytes(binding->data, binding->dataLen > MAX_HID_DATA_BYTES ? MAX_HID_DATA_BYTES : binding->dataLen,
				hexBuf, sizeof(hexBuf) / sizeof(hexBuf[0]));

			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("Type"), (unsigned int)binding->type);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("VK"), (unsigned int)binding->vk);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("MakeCode"), (unsigned int)binding->makeCode);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("KeyFlags"), (unsigned int)binding->keyFlags);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("MouseButtonFlags"), (unsigned int)binding->mouseButtonFlags);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("UsagePage"), (unsigned int)binding->usagePage);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("Usage"), (unsigned int)binding->usage);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("VendorId"), (unsigned int)binding->vendorId);
			ok = ok && WriteIniUInt(iniPath, TEXT("KeyBinding"), TEXT("ProductId"), (unsigned int)binding->productId);
			ok = ok && WritePrivateProfileString(TEXT("KeyBinding"), TEXT("Data"), hexBuf, iniPath);
		}
		else
		{
			ok = WritePrivateProfileString(TEXT("KeyBinding"), NULL, NULL, iniPath);
		}
		if (ok) return;
	}

	if (gbPortable) return;

	HKEY hKeyMain = HKEY_CURRENT_USER;
	const TCHAR *subKey = TEXT("SOFTWARE\\danielgjackson\\" TITLE_SAFE);
	HKEY hKey = NULL;
	DWORD dwDisposition = 0;
	LSTATUS status = RegCreateKeyEx(hKeyMain, subKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, &dwDisposition);
	if (status != ERROR_SUCCESS) return;

	if (binding && binding->type != BIND_NONE)
	{
		KeyBinding toSave = *binding;
		toSave.magic = BIND_REG_MAGIC;
		toSave.version = BIND_REG_VERSION;
		if (toSave.dataLen > MAX_HID_DATA_BYTES) toSave.dataLen = MAX_HID_DATA_BYTES;
		RegSetValueEx(hKey, BIND_REG_VALUE, 0, REG_BINARY, (const BYTE *)&toSave, (DWORD)sizeof(toSave));
	}
	else
	{
		RegDeleteValue(hKey, BIND_REG_VALUE);
	}
	RegCloseKey(hKey);
}

static void FormatKeyBinding(const KeyBinding *binding, TCHAR *buf, size_t bufLen)
{
	if (!buf || bufLen == 0) return;
	if (!binding || binding->type == BIND_NONE)
	{
		_sntprintf(buf, bufLen, TEXT("未绑定（仅默认 Win+Shift+D）"));
		return;
	}

	if (binding->type == BIND_KEYBOARD)
	{
		TCHAR keyName[64] = TEXT("");
		if (binding->makeCode != 0)
		{
			LONG lParam = (LONG)(binding->makeCode << 16);
			if (binding->keyFlags & RI_KEY_E0) lParam |= (1L << 24);
			GetKeyNameText(lParam, keyName, (int)(sizeof(keyName) / sizeof(keyName[0])));
		}
		if (keyName[0] != TEXT('\0'))
		{
			_sntprintf(buf, bufLen, TEXT("键盘：%s（VK=0x%02X，SC=0x%02X）"), keyName, binding->vk, binding->makeCode);
		}
		else
		{
			_sntprintf(buf, bufLen, TEXT("键盘：VK=0x%02X，SC=0x%02X，Flags=0x%02X"), binding->vk, binding->makeCode, binding->keyFlags);
		}
		return;
	}

	if (binding->type == BIND_MOUSE)
	{
		const TCHAR *btnName = TEXT("鼠标按键");
		switch (binding->mouseButtonFlags)
		{
		case RI_MOUSE_MIDDLE_BUTTON_DOWN:  btnName = TEXT("鼠标中键"); break;
		case RI_MOUSE_RIGHT_BUTTON_DOWN:   btnName = TEXT("鼠标右键"); break;
		case RI_MOUSE_BUTTON_4_DOWN:       btnName = TEXT("鼠标侧键 1 (XButton1)"); break;
		case RI_MOUSE_BUTTON_5_DOWN:       btnName = TEXT("鼠标侧键 2 (XButton2)"); break;
		case RI_MOUSE_LEFT_BUTTON_DOWN:    btnName = TEXT("鼠标左键"); break;
		default: break;
		}
		_sntprintf(buf, bufLen, TEXT("%s（Flags=0x%04X）"), btnName, binding->mouseButtonFlags);
		return;
	}

	if (binding->type == BIND_HID)
	{
		_sntprintf(buf, bufLen, TEXT("HID 按键（UP=0x%02X U=0x%02X VID=%04X PID=%04X）"),
			(unsigned int)binding->usagePage, (unsigned int)binding->usage,
			(unsigned int)binding->vendorId, (unsigned int)binding->productId);
		return;
	}

	_sntprintf(buf, bufLen, TEXT("未知按键"));
}

static void UnregisterAllRawInput(void)
{
	if (gRegisteredRidCount == 0) return;

	RAWINPUTDEVICE removeList[MAX_REGISTERED_RIDS];
	for (UINT i = 0; i < gRegisteredRidCount; i++)
	{
		removeList[i].usUsagePage = gRegisteredRids[i].usUsagePage;
		removeList[i].usUsage = gRegisteredRids[i].usUsage;
		removeList[i].dwFlags = RIDEV_REMOVE;
		removeList[i].hwndTarget = NULL;
	}
	RegisterRawInputDevices(removeList, gRegisteredRidCount, sizeof(RAWINPUTDEVICE));
	gRegisteredRidCount = 0;
}

static BOOL AddUniqueRid(RAWINPUTDEVICE *list, UINT *count, USHORT usagePage, USHORT usage, HWND hwnd)
{
	if (*count >= MAX_REGISTERED_RIDS) return FALSE;
	for (UINT i = 0; i < *count; i++)
	{
		if (list[i].usUsagePage == usagePage && list[i].usUsage == usage)
		{
			return TRUE;
		}
	}
	list[*count].usUsagePage = usagePage;
	list[*count].usUsage = usage;
	list[*count].dwFlags = RIDEV_INPUTSINK;
	list[*count].hwndTarget = hwnd;
	(*count)++;
	return TRUE;
}

// 空闲时按需注册：仅监听已绑定的那一类设备，保证最低开销
static void RegisterActiveRawInput(HWND hwnd)
{
	UnregisterAllRawInput();
	if (gKeyBinding.type == BIND_NONE) return;

	RAWINPUTDEVICE list[MAX_REGISTERED_RIDS];
	UINT count = 0;

	if (gKeyBinding.type == BIND_KEYBOARD)
	{
		AddUniqueRid(list, &count, 0x01, 0x06, hwnd);
	}
	else if (gKeyBinding.type == BIND_MOUSE)
	{
		AddUniqueRid(list, &count, 0x01, 0x02, hwnd);
	}
	else if (gKeyBinding.type == BIND_HID)
	{
		AddUniqueRid(list, &count, gKeyBinding.usagePage, gKeyBinding.usage, hwnd);
	}

	if (count > 0 && RegisterRawInputDevices(list, count, sizeof(RAWINPUTDEVICE)))
	{
		memcpy(gRegisteredRids, list, count * sizeof(RAWINPUTDEVICE));
		gRegisteredRidCount = count;
	}
	else if (count > 0)
	{
		_ftprintf(stderr, TEXT("ERROR: RegisterRawInputDevices() failed: 0x%08x\n"), GetLastError());
	}
}

static void FormatHexBytes(const BYTE *data, UINT len, TCHAR *buf, size_t bufLen)
{
	if (!buf || bufLen == 0) return;
	buf[0] = TEXT('\0');
	size_t pos = 0;
	for (UINT i = 0; i < len && pos + 4 < bufLen; i++)
	{
		pos += (size_t)_sntprintf(buf + pos, bufLen - pos, i == 0 ? TEXT("%02X") : TEXT(" %02X"), data[i]);
	}
}

// 录制时临时注册输入设备；默认跳过通用鼠标/键盘及未勾选的厂商私有 HID，防止鼠标移动误捕
static void RegisterRecordingRawInput(HWND hwnd)
{
	UnregisterAllRawInput();

	RAWINPUTDEVICE list[MAX_REGISTERED_RIDS];
	UINT count = 0;

	AddUniqueRid(list, &count, 0x01, 0x06, hwnd);	// 键盘（含 F13-F24 与扩展键）
	AddUniqueRid(list, &count, 0x01, 0x02, hwnd);	// 鼠标（仅捕获中键/侧键/右键，忽略移动）
	AddUniqueRid(list, &count, 0x0C, 0x01, hwnd);	// Consumer Control（多媒体/系统功能键）

	if (gbRecordVendorHid)
	{
		UINT numDevices = 0;
		if (GetRawInputDeviceList(NULL, &numDevices, sizeof(RAWINPUTDEVICELIST)) == 0 && numDevices > 0)
		{
			PRAWINPUTDEVICELIST pDevices = (PRAWINPUTDEVICELIST)malloc(numDevices * sizeof(RAWINPUTDEVICELIST));
			if (pDevices)
			{
				if (GetRawInputDeviceList(pDevices, &numDevices, sizeof(RAWINPUTDEVICELIST)) != (UINT)-1)
				{
					for (UINT i = 0; i < numDevices; i++)
					{
						if (pDevices[i].dwType != RIM_TYPEHID) continue;
						RID_DEVICE_INFO info;
						UINT infoSize = sizeof(info);
						info.cbSize = sizeof(info);
						if (GetRawInputDeviceInfo(pDevices[i].hDevice, RIDI_DEVICEINFO, &info, &infoSize) != (UINT)-1)
						{
							USHORT up = info.hid.usUsagePage;
							USHORT u = info.hid.usUsage;
							if (up == 0) continue;
							// 跳过通用桌面指针/鼠标/键盘，避免鼠标移动产生重复的 HID 噪音报文
							if (up == 0x01 && (u == 0x01 || u == 0x02 || u == 0x06)) continue;
							if (gbHasConsole)
							{
								_tprintf(TEXT("RAWINPUT 枚举厂商 HID: UP=0x%02X U=0x%02X VID=%04X PID=%04X\n"),
									(unsigned int)up, (unsigned int)u,
									(unsigned int)info.hid.dwVendorId, (unsigned int)info.hid.dwProductId);
							}
							AddUniqueRid(list, &count, up, u, hwnd);
						}
					}
				}
				free(pDevices);
			}
		}
	}

	if (count > 0 && RegisterRawInputDevices(list, count, sizeof(RAWINPUTDEVICE)))
	{
		memcpy(gRegisteredRids, list, count * sizeof(RAWINPUTDEVICE));
		gRegisteredRidCount = count;
		if (gbHasConsole)
		{
			_tprintf(TEXT("RAWINPUT 录制模式已注册 %u 个设备类别（厂商 HID=%d）。\n"), count, gbRecordVendorHid ? 1 : 0);
		}
	}
	else if (count > 0)
	{
		_ftprintf(stderr, TEXT("ERROR: 录制模式 RegisterRawInputDevices() 失败: 0x%08x\n"), GetLastError());
	}
}

static BOOL IsAllZeroBytes(const BYTE *data, UINT len)
{
	for (UINT i = 0; i < len; i++)
	{
		if (data[i] != 0) return FALSE;
	}
	return TRUE;
}

static void HandleRawInput(HWND hwnd, LPARAM lParam)
{
	UINT dwSize = 0;
	if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, NULL, &dwSize, sizeof(RAWINPUTHEADER)) != 0 || dwSize == 0)
	{
		return;
	}

	BYTE stackBuf[128];
	BYTE *pBuf = stackBuf;
	if (dwSize > sizeof(stackBuf))
	{
		pBuf = (BYTE *)malloc(dwSize);
		if (!pBuf) return;
	}

	if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, pBuf, &dwSize, sizeof(RAWINPUTHEADER)) != dwSize)
	{
		if (pBuf != stackBuf) free(pBuf);
		return;
	}

	RAWINPUT *raw = (RAWINPUT *)pBuf;

	if (gbRecordingKey)
	{
		// 刚打开录制窗口的 250ms 内忽略残留输入包（避免菜单点击/切换窗口误触）
		if (GetTickCount() - gRecordStartTick < 250)
		{
			if (pBuf != stackBuf) free(pBuf);
			return;
		}

		KeyBinding captured = { 0 };
		BOOL gotValid = FALSE;

		if (raw->header.dwType == RIM_TYPEKEYBOARD)
		{
			const RAWKEYBOARD *kb = &raw->data.keyboard;
			if (gbHasConsole)
			{
				_tprintf(TEXT("RAWINPUT 键盘: VK=0x%02X SC=0x%02X Flags=0x%02X Msg=0x%04X\n"),
					(unsigned int)kb->VKey, (unsigned int)kb->MakeCode, (unsigned int)kb->Flags, (unsigned int)kb->Message);
			}
			if (!(kb->Flags & RI_KEY_BREAK) && kb->VKey != VK_ESCAPE)
			{
				captured.type = BIND_KEYBOARD;
				captured.vk = kb->VKey;
				captured.makeCode = kb->MakeCode;
				captured.keyFlags = (USHORT)(kb->Flags & (RI_KEY_E0 | RI_KEY_E1));
				gotValid = TRUE;
			}
		}
		else if (raw->header.dwType == RIM_TYPEMOUSE)
		{
			USHORT btnFlags = raw->data.mouse.usButtonFlags;
			if (gbHasConsole && btnFlags != 0)
			{
				_tprintf(TEXT("RAWINPUT 鼠标: usButtonFlags=0x%04X\n"), (unsigned int)btnFlags);
			}
			USHORT downMask = btnFlags & (
				RI_MOUSE_RIGHT_BUTTON_DOWN |
				RI_MOUSE_MIDDLE_BUTTON_DOWN |
				RI_MOUSE_BUTTON_4_DOWN |
				RI_MOUSE_BUTTON_5_DOWN);
			if (downMask != 0)
			{
				captured.type = BIND_MOUSE;
				captured.mouseButtonFlags = downMask;
				gotValid = TRUE;
			}
		}
		else if (raw->header.dwType == RIM_TYPEHID)
		{
			const RAWHID *hid = &raw->data.hid;
			if (hid->dwCount > 0 && hid->dwSizeHid > 0)
			{
				UINT copyLen = hid->dwSizeHid < MAX_HID_DATA_BYTES ? hid->dwSizeHid : MAX_HID_DATA_BYTES;
				RID_DEVICE_INFO info;
				UINT infoSize = sizeof(info);
				info.cbSize = sizeof(info);
				BOOL hasInfo = (GetRawInputDeviceInfo(raw->header.hDevice, RIDI_DEVICEINFO, &info, &infoSize) != (UINT)-1);
				if (gbHasConsole && hasInfo)
				{
					TCHAR hexBuf[MAX_HID_DATA_BYTES * 3 + 4];
					FormatHexBytes(hid->bRawData, copyLen, hexBuf, sizeof(hexBuf) / sizeof(hexBuf[0]));
					_tprintf(TEXT("RAWINPUT HID: UP=0x%02X U=0x%02X VID=%04X PID=%04X Size=%u Data=[%s]\n"),
						(unsigned int)info.hid.usUsagePage, (unsigned int)info.hid.usUsage,
						(unsigned int)info.hid.dwVendorId, (unsigned int)info.hid.dwProductId,
						(unsigned int)hid->dwSizeHid, hexBuf);
				}
				if (hasInfo && !IsAllZeroBytes(hid->bRawData, copyLen))
				{
					captured.type = BIND_HID;
					captured.usagePage = info.hid.usUsagePage;
					captured.usage = info.hid.usUsage;
					captured.vendorId = info.hid.dwVendorId;
					captured.productId = info.hid.dwProductId;
					captured.dataLen = copyLen;
					memcpy(captured.data, hid->bRawData, copyLen);
					gotValid = TRUE;
				}
			}
		}

		if (gotValid)
		{
			gPendingBinding = captured;
			if (ghBindStatus)
			{
				TCHAR statusText[256] = TEXT("");
				TCHAR keyText[192] = TEXT("");
				FormatKeyBinding(&gPendingBinding, keyText, sizeof(keyText) / sizeof(keyText[0]));
				_sntprintf(statusText, sizeof(statusText) / sizeof(statusText[0]), TEXT("已捕获：%s\r\n点击“保存”生效。"), keyText);
				SetWindowText(ghBindStatus, statusText);
			}
		}
	}
	else if (gKeyBinding.type != BIND_NONE)
	{
		if (gKeyBinding.type == BIND_MOUSE && raw->header.dwType == RIM_TYPEMOUSE)
		{
			USHORT btnFlags = raw->data.mouse.usButtonFlags;
			if (btnFlags != 0 && (btnFlags & gKeyBinding.mouseButtonFlags) != 0)
			{
				ToggleDarkLight(TRUE);
			}
		}
		else if (gKeyBinding.type == BIND_KEYBOARD && raw->header.dwType == RIM_TYPEKEYBOARD)
		{
			const RAWKEYBOARD *kb = &raw->data.keyboard;
			USHORT extFlags = (USHORT)(kb->Flags & (RI_KEY_E0 | RI_KEY_E1));
			BOOL match = (gKeyBinding.makeCode != 0)
				? (kb->MakeCode == gKeyBinding.makeCode && extFlags == gKeyBinding.keyFlags)
				: (kb->VKey == gKeyBinding.vk);
			if (match)
			{
				if (kb->Flags & RI_KEY_BREAK)
				{
					gbKeyHeld = FALSE;
				}
				else if (!gbKeyHeld)
				{
					gbKeyHeld = TRUE;
					ToggleDarkLight(TRUE);
				}
			}
		}
		else if (gKeyBinding.type == BIND_HID && raw->header.dwType == RIM_TYPEHID)
		{
			const RAWHID *hid = &raw->data.hid;
			if (hid->dwCount > 0 && hid->dwSizeHid >= gKeyBinding.dataLen)
			{
				BOOL dataMatch = (memcmp(hid->bRawData, gKeyBinding.data, gKeyBinding.dataLen) == 0);
				if (!dataMatch)
				{
					// 兼容带 Report ID 的抬起包（首字节非零但其余字节清零）及不同键位报文
					gbKeyHeld = FALSE;
				}
				else if (!gbKeyHeld)
				{
					RID_DEVICE_INFO info;
					UINT infoSize = sizeof(info);
					info.cbSize = sizeof(info);
					if (GetRawInputDeviceInfo(raw->header.hDevice, RIDI_DEVICEINFO, &info, &infoSize) != (UINT)-1 &&
						info.hid.usUsagePage == gKeyBinding.usagePage &&
						info.hid.usUsage == gKeyBinding.usage &&
						info.hid.dwVendorId == gKeyBinding.vendorId &&
						info.hid.dwProductId == gKeyBinding.productId)
					{
						gbKeyHeld = TRUE;
						ToggleDarkLight(TRUE);
					}
				}
			}
		}
	}

	if (pBuf != stackBuf) free(pBuf);
	(void)hwnd;
}

static LRESULT CALLBACK BindKeyDlgProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_BIND_SAVE:
			gKeyBinding = gPendingBinding;
			SaveKeyBinding(&gKeyBinding);
			gbKeyHeld = FALSE;
			DestroyWindow(hwnd);
			return 0;
		case IDC_BIND_CLEAR:
			memset(&gKeyBinding, 0, sizeof(gKeyBinding));
			memset(&gPendingBinding, 0, sizeof(gPendingBinding));
			SaveKeyBinding(NULL);
			gbKeyHeld = FALSE;
			DestroyWindow(hwnd);
			return 0;
		case IDC_BIND_CANCEL:
			DestroyWindow(hwnd);
			return 0;
		case IDC_BIND_VENDOR_HID:
			gbRecordVendorHid = (IsDlgButtonChecked(hwnd, IDC_BIND_VENDOR_HID) == BST_CHECKED);
			gRecordStartTick = GetTickCount();
			RegisterRecordingRawInput(ghWndMain);
			return 0;
		}
		break;

	case WM_SETTINGCHANGE:
		if (lParam != 0 && _tcscmp((const TCHAR *)lParam, TEXT("ImmersiveColorSet")) == 0)
		{
			ApplyWindowDarkMode(hwnd);
			InvalidateRect(hwnd, NULL, TRUE);
		}
		return 0;

	case WM_ERASEBKGND:
		if (IsLight() == 0)
		{
			RECT rc;
			GetClientRect(hwnd, &rc);
			FillRect((HDC)wParam, &rc, GetDarkBgBrush());
			return 1;
		}
		break;

	case WM_CTLCOLORDLG:
		if (IsLight() == 0)
		{
			return (INT_PTR)GetDarkBgBrush();
		}
		break;

	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLORBTN:
		if (IsLight() == 0)
		{
			HDC hdc = (HDC)wParam;
			SetTextColor(hdc, RGB(240, 240, 240));
			SetBkColor(hdc, RGB(32, 32, 32));
			return (INT_PTR)GetDarkBgBrush();
		}
		break;

	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE)
		{
			DestroyWindow(hwnd);
			return 0;
		}
		break;

	case WM_CLOSE:
		DestroyWindow(hwnd);
		return 0;

	case WM_DESTROY:
		gbRecordingKey = FALSE;
		gbRecordVendorHid = FALSE;
		ghWndBindDlg = NULL;
		ghBindStatus = NULL;
		if (!ghWndAboutDlg) ReleaseDarkBgBrush();
		RegisterActiveRawInput(ghWndMain);
		TrimProcessMemory();
		return 0;
	}
	return DefWindowProc(hwnd, message, wParam, lParam);
}

static int ScaleDpi(int value, int dpi)
{
	return MulDiv(value, dpi, 96);
}

static void ShowBindKeyDialog(HWND hwndParent)
{
	if (ghWndBindDlg && IsWindow(ghWndBindDlg))
	{
		SetForegroundWindow(ghWndBindDlg);
		return;
	}

	static BOOL sRegistered = FALSE;
	if (!sRegistered)
	{
		WNDCLASSEX wc = { sizeof(wc) };
		wc.lpfnWndProc = BindKeyDlgProc;
		wc.hInstance = ghInstance;
		wc.hIcon = LoadIcon(ghInstance, TEXT("MAINICON"));
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		wc.lpszClassName = BIND_DLG_CLASS;
		RegisterClassEx(&wc);
		sRegistered = TRUE;
	}

	// 读取屏幕 DPI，按比例计算客户区与控件尺寸，避免高分屏裁切或错位
	HDC hdcScreen = GetDC(NULL);
	int dpi = hdcScreen ? GetDeviceCaps(hdcScreen, LOGPIXELSY) : 96;
	if (hdcScreen) ReleaseDC(NULL, hdcScreen);
	if (dpi <= 0) dpi = 96;

	DWORD dwStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	DWORD dwExStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;

	int clientW = ScaleDpi(460, dpi);
	int clientH = ScaleDpi(190, dpi);
	RECT rcWin = { 0, 0, clientW, clientH };
	AdjustWindowRectEx(&rcWin, dwStyle, FALSE, dwExStyle);
	int winW = rcWin.right - rcWin.left;
	int winH = rcWin.bottom - rcWin.top;

	RECT rcWork = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	SystemParametersInfo(SPI_GETWORKAREA, 0, &rcWork, 0);
	int posX = rcWork.left + ((rcWork.right - rcWork.left) - winW) / 2;
	int posY = rcWork.top + ((rcWork.bottom - rcWork.top) - winH) / 2;

	// 先不加 WS_VISIBLE，等所有控件创建、字体设置与布局完成后再统一显示
	HWND hDlg = CreateWindowEx(
		dwExStyle,
		BIND_DLG_CLASS,
		TEXT("绑定自定义按键"),
		dwStyle,
		posX, posY, winW, winH,
		hwndParent, NULL, ghInstance, NULL);
	if (!hDlg) return;

	ghWndBindDlg = hDlg;
	gPendingBinding = gKeyBinding;
	gbRecordVendorHid = FALSE;

	int margin = ScaleDpi(20, dpi);
	int btnGap = ScaleDpi(10, dpi);
	int btnH = ScaleDpi(32, dpi);
	int btnSaveW = ScaleDpi(84, dpi);
	int btnClearW = ScaleDpi(96, dpi);
	int btnCancelW = ScaleDpi(84, dpi);
	int btnY = clientH - margin - btnH;

	TCHAR currentText[192] = TEXT("");
	TCHAR statusText[256] = TEXT("");
	FormatKeyBinding(&gKeyBinding, currentText, sizeof(currentText) / sizeof(currentText[0]));
	_sntprintf(statusText, sizeof(statusText) / sizeof(statusText[0]),
		TEXT("请按下任意键（键盘 / 鼠标侧键 / 多媒体键）…\r\n当前：%s"), currentText);

	ghBindStatus = CreateWindowEx(0, TEXT("STATIC"), statusText,
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		margin, ScaleDpi(18, dpi), clientW - margin * 2, ScaleDpi(64, dpi),
		hDlg, (HMENU)IDC_BIND_STATUS, ghInstance, NULL);

	HWND hChkVendor = CreateWindowEx(0, TEXT("BUTTON"), TEXT("监听厂商原始 HID 设备（仅用于未映射的特殊宏键）"),
		WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
		margin, ScaleDpi(92, dpi), clientW - margin * 2, ScaleDpi(24, dpi),
		hDlg, (HMENU)IDC_BIND_VENDOR_HID, ghInstance, NULL);

	int btnCancelX = clientW - margin - btnCancelW;
	int btnClearX = btnCancelX - btnGap - btnClearW;
	int btnSaveX = btnClearX - btnGap - btnSaveW;

	HWND hBtnSave = CreateWindowEx(0, TEXT("BUTTON"), TEXT("保存"),
		WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
		btnSaveX, btnY, btnSaveW, btnH,
		hDlg, (HMENU)IDC_BIND_SAVE, ghInstance, NULL);
	HWND hBtnClear = CreateWindowEx(0, TEXT("BUTTON"), TEXT("清除绑定"),
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
		btnClearX, btnY, btnClearW, btnH,
		hDlg, (HMENU)IDC_BIND_CLEAR, ghInstance, NULL);
	HWND hBtnCancel = CreateWindowEx(0, TEXT("BUTTON"), TEXT("取消"),
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
		btnCancelX, btnY, btnCancelW, btnH,
		hDlg, (HMENU)IDC_BIND_CANCEL, ghInstance, NULL);

	if (hDlgFont)
	{
		SendMessage(ghBindStatus, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hChkVendor, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnSave, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnClear, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnCancel, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
	}

	gRecordStartTick = GetTickCount();
	gbRecordingKey = TRUE;
	RegisterRecordingRawInput(ghWndMain);
	ApplyWindowDarkMode(hDlg);
	ShowWindow(hDlg, SW_SHOW);
	UpdateWindow(hDlg);
	SetForegroundWindow(hDlg);
}

static LRESULT CALLBACK AboutDlgProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_ABOUT_HOME:
			ShellExecute(hwnd, TEXT("open"), TEXT("https://github.com/danielgjackson/toggle-dark-light/#readme"), NULL, NULL, SW_SHOW);
			return 0;
		case IDC_ABOUT_UPDATE:
			QueryUpdate();
			return 0;
		case IDC_ABOUT_OK:
			DestroyWindow(hwnd);
			return 0;
		}
		break;

	case WM_SETTINGCHANGE:
		if (lParam != 0 && _tcscmp((const TCHAR *)lParam, TEXT("ImmersiveColorSet")) == 0)
		{
			ApplyWindowDarkMode(hwnd);
			InvalidateRect(hwnd, NULL, TRUE);
		}
		return 0;

	case WM_ERASEBKGND:
		if (IsLight() == 0)
		{
			RECT rc;
			GetClientRect(hwnd, &rc);
			FillRect((HDC)wParam, &rc, GetDarkBgBrush());
			return 1;
		}
		break;

	case WM_CTLCOLORDLG:
		if (IsLight() == 0)
		{
			return (INT_PTR)GetDarkBgBrush();
		}
		break;

	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLORBTN:
		if (IsLight() == 0)
		{
			HDC hdc = (HDC)wParam;
			SetTextColor(hdc, RGB(240, 240, 240));
			SetBkColor(hdc, RGB(32, 32, 32));
			return (INT_PTR)GetDarkBgBrush();
		}
		break;

	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE)
		{
			DestroyWindow(hwnd);
			return 0;
		}
		break;

	case WM_CLOSE:
		DestroyWindow(hwnd);
		return 0;

	case WM_DESTROY:
		ghWndAboutDlg = NULL;
		if (!ghWndBindDlg) ReleaseDarkBgBrush();
		TrimProcessMemory();
		return 0;
	}
	return DefWindowProc(hwnd, message, wParam, lParam);
}

static void ShowAboutDialog(HWND hwndParent)
{
	if (ghWndAboutDlg && IsWindow(ghWndAboutDlg))
	{
		SetForegroundWindow(ghWndAboutDlg);
		return;
	}

	static BOOL sRegistered = FALSE;
	if (!sRegistered)
	{
		WNDCLASSEX wc = { sizeof(wc) };
		wc.lpfnWndProc = AboutDlgProc;
		wc.hInstance = ghInstance;
		wc.hIcon = LoadIcon(ghInstance, TEXT("MAINICON"));
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		wc.lpszClassName = ABOUT_DLG_CLASS;
		RegisterClassEx(&wc);
		sRegistered = TRUE;
	}

	HDC hdcScreen = GetDC(NULL);
	int dpi = hdcScreen ? GetDeviceCaps(hdcScreen, LOGPIXELSY) : 96;
	if (hdcScreen) ReleaseDC(NULL, hdcScreen);
	if (dpi <= 0) dpi = 96;

	DWORD dwStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	DWORD dwExStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;

	int clientW = ScaleDpi(440, dpi);
	int clientH = ScaleDpi(185, dpi);
	RECT rcWin = { 0, 0, clientW, clientH };
	AdjustWindowRectEx(&rcWin, dwStyle, FALSE, dwExStyle);
	int winW = rcWin.right - rcWin.left;
	int winH = rcWin.bottom - rcWin.top;

	RECT rcWork = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	SystemParametersInfo(SPI_GETWORKAREA, 0, &rcWork, 0);
	int posX = rcWork.left + ((rcWork.right - rcWork.left) - winW) / 2;
	int posY = rcWork.top + ((rcWork.bottom - rcWork.top) - winH) / 2;

	HWND hDlg = CreateWindowEx(
		dwExStyle,
		ABOUT_DLG_CLASS,
		TEXT("关于 " TITLE),
		dwStyle,
		posX, posY, winW, winH,
		hwndParent, NULL, ghInstance, NULL);
	if (!hDlg) return;

	ghWndAboutDlg = hDlg;

	int margin = ScaleDpi(20, dpi);
	int iconSize = ScaleDpi(48, dpi);
	int textX = margin + iconSize + ScaleDpi(16, dpi);
	int textW = clientW - textX - margin;

	HWND hIcon = CreateWindowEx(0, TEXT("STATIC"), NULL,
		WS_CHILD | WS_VISIBLE | SS_ICON | SS_REALSIZECONTROL,
		margin, margin, iconSize, iconSize,
		hDlg, NULL, ghInstance, NULL);
	SendMessage(hIcon, STM_SETIMAGE, IMAGE_ICON, (LPARAM)LoadIcon(ghInstance, TEXT("MAINICON")));

	TCHAR szHeader[128] = TEXT("");
	_sntprintf(szHeader, sizeof(szHeader) / sizeof(szHeader[0]), TEXT("%s  V%d.%d.%d"), TITLE, gVersion[0], gVersion[1], gVersion[2]);

	HWND hTitle = CreateWindowEx(0, TEXT("STATIC"), szHeader,
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		textX, margin, textW, ScaleDpi(24, dpi),
		hDlg, NULL, ghInstance, NULL);

	HWND hDesc = CreateWindowEx(0, TEXT("STATIC"),
		TEXT("一键切换 Windows 深色/浅色模式（支持自定义主题快照）。\r\n默认快捷键：Win+Shift+D，也可在右键菜单绑定任意键。"),
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		textX, margin + ScaleDpi(28, dpi), textW, ScaleDpi(42, dpi),
		hDlg, NULL, ghInstance, NULL);

	HWND hFooter = CreateWindowEx(0, TEXT("STATIC"),
		TEXT("基于 MIT 许可证开源，\u00A9" COPYRIGHT_YEAR " " COPYRIGHT_NAME "。"),
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		margin, ScaleDpi(96, dpi), clientW - margin * 2, ScaleDpi(22, dpi),
		hDlg, NULL, ghInstance, NULL);

	int btnGap = ScaleDpi(10, dpi);
	int btnH = ScaleDpi(32, dpi);
	int btnY = clientH - margin - btnH;
	int btnOkW = ScaleDpi(80, dpi);
	int btnUpdW = ScaleDpi(92, dpi);
	int btnHomeW = ScaleDpi(92, dpi);

	int btnOkX = clientW - margin - btnOkW;
	int btnUpdX = btnOkX - btnGap - btnUpdW;
	int btnHomeX = btnUpdX - btnGap - btnHomeW;

	HWND hBtnHome = CreateWindowEx(0, TEXT("BUTTON"), TEXT("项目主页"),
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
		btnHomeX, btnY, btnHomeW, btnH,
		hDlg, (HMENU)IDC_ABOUT_HOME, ghInstance, NULL);
	HWND hBtnUpd = CreateWindowEx(0, TEXT("BUTTON"), TEXT("检查更新"),
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
		btnUpdX, btnY, btnUpdW, btnH,
		hDlg, (HMENU)IDC_ABOUT_UPDATE, ghInstance, NULL);
	HWND hBtnOk = CreateWindowEx(0, TEXT("BUTTON"), TEXT("确定"),
		WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
		btnOkX, btnY, btnOkW, btnH,
		hDlg, (HMENU)IDC_ABOUT_OK, ghInstance, NULL);

	if (hDlgFont)
	{
		SendMessage(hTitle, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hDesc, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hFooter, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnHome, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnUpd, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		SendMessage(hBtnOk, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
	}

	ApplyWindowDarkMode(hDlg);
	ShowWindow(hDlg, SW_SHOW);
	UpdateWindow(hDlg);
	SetForegroundWindow(hDlg);
}

typedef struct {
	int result;
	BOOL done;
} ModernMsgState;

static LRESULT CALLBACK ModernMsgDlgProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	ModernMsgState *state = (ModernMsgState *)GetWindowLongPtr(hwnd, GWLP_USERDATA);
	switch (message)
	{
	case WM_NCCREATE:
		{
			CREATESTRUCT *cs = (CREATESTRUCT *)lParam;
			SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
		}
		return TRUE;

	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
		{
			if (state)
			{
				state->result = LOWORD(wParam);
				state->done = TRUE;
			}
			DestroyWindow(hwnd);
			return 0;
		}
		break;

	case WM_SETTINGCHANGE:
		if (lParam != 0 && _tcscmp((const TCHAR *)lParam, TEXT("ImmersiveColorSet")) == 0)
		{
			ApplyWindowDarkMode(hwnd);
			InvalidateRect(hwnd, NULL, TRUE);
		}
		return 0;

	case WM_ERASEBKGND:
		if (IsLight() == 0)
		{
			RECT rc;
			GetClientRect(hwnd, &rc);
			FillRect((HDC)wParam, &rc, GetDarkBgBrush());
			return 1;
		}
		break;

	case WM_CTLCOLORDLG:
		if (IsLight() == 0) return (INT_PTR)GetDarkBgBrush();
		break;

	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLORBTN:
		if (IsLight() == 0)
		{
			HDC hdc = (HDC)wParam;
			SetTextColor(hdc, RGB(240, 240, 240));
			SetBkColor(hdc, RGB(32, 32, 32));
			return (INT_PTR)GetDarkBgBrush();
		}
		break;

	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE)
		{
			if (state)
			{
				state->result = IDCANCEL;
				state->done = TRUE;
			}
			DestroyWindow(hwnd);
			return 0;
		}
		break;

	case WM_CLOSE:
		if (state)
		{
			state->result = IDCANCEL;
			state->done = TRUE;
		}
		DestroyWindow(hwnd);
		return 0;
	}
	return DefWindowProc(hwnd, message, wParam, lParam);
}

static int ShowModernMessageDialog(HWND hwndParent, const TCHAR *title, const TCHAR *message, BOOL showCancel)
{
	static BOOL sRegistered = FALSE;
	if (!sRegistered)
	{
		WNDCLASSEX wc = { sizeof(wc) };
		wc.lpfnWndProc = ModernMsgDlgProc;
		wc.hInstance = ghInstance;
		wc.hIcon = LoadIcon(ghInstance, TEXT("MAINICON"));
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		wc.lpszClassName = MSGBOX_DLG_CLASS;
		RegisterClassEx(&wc);
		sRegistered = TRUE;
	}

	HDC hdcScreen = GetDC(NULL);
	int dpi = hdcScreen ? GetDeviceCaps(hdcScreen, LOGPIXELSY) : 96;
	if (hdcScreen) ReleaseDC(NULL, hdcScreen);
	if (dpi <= 0) dpi = 96;

	DWORD dwStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	DWORD dwExStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;

	int clientW = ScaleDpi(380, dpi);
	int clientH = ScaleDpi(140, dpi);
	RECT rcWin = { 0, 0, clientW, clientH };
	AdjustWindowRectEx(&rcWin, dwStyle, FALSE, dwExStyle);
	int winW = rcWin.right - rcWin.left;
	int winH = rcWin.bottom - rcWin.top;

	RECT rcWork = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	SystemParametersInfo(SPI_GETWORKAREA, 0, &rcWork, 0);
	int posX = rcWork.left + ((rcWork.right - rcWork.left) - winW) / 2;
	int posY = rcWork.top + ((rcWork.bottom - rcWork.top) - winH) / 2;

	ModernMsgState state = { IDCANCEL, FALSE };
	HWND hDlg = CreateWindowEx(
		dwExStyle,
		MSGBOX_DLG_CLASS,
		title ? title : TITLE,
		dwStyle,
		posX, posY, winW, winH,
		hwndParent, NULL, ghInstance, &state);
	if (!hDlg) return IDCANCEL;

	int margin = ScaleDpi(20, dpi);
	int btnW = ScaleDpi(80, dpi);
	int btnH = ScaleDpi(30, dpi);
	int btnGap = ScaleDpi(10, dpi);
	int btnY = clientH - margin - btnH;

	HWND hText = CreateWindowEx(0, TEXT("STATIC"), message ? message : TEXT(""),
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		margin, margin, clientW - margin * 2, ScaleDpi(60, dpi),
		hDlg, NULL, ghInstance, NULL);

	HWND hBtnOk = NULL;
	HWND hBtnCancel = NULL;
	if (showCancel)
	{
		hBtnCancel = CreateWindowEx(0, TEXT("BUTTON"), TEXT("取消"),
			WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
			clientW - margin - btnW, btnY, btnW, btnH,
			hDlg, (HMENU)IDCANCEL, ghInstance, NULL);
		hBtnOk = CreateWindowEx(0, TEXT("BUTTON"), TEXT("确定"),
			WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
			clientW - margin - btnW * 2 - btnGap, btnY, btnW, btnH,
			hDlg, (HMENU)IDOK, ghInstance, NULL);
	}
	else
	{
		hBtnOk = CreateWindowEx(0, TEXT("BUTTON"), TEXT("确定"),
			WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
			clientW - margin - btnW, btnY, btnW, btnH,
			hDlg, (HMENU)IDOK, ghInstance, NULL);
	}

	if (hDlgFont)
	{
		SendMessage(hText, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		if (hBtnOk) SendMessage(hBtnOk, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
		if (hBtnCancel) SendMessage(hBtnCancel, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
	}

	BOOL disabledParent = FALSE;
	if (hwndParent && IsWindow(hwndParent) && hwndParent != ghWndMain)
	{
		EnableWindow(hwndParent, FALSE);
		disabledParent = TRUE;
	}

	ApplyWindowDarkMode(hDlg);
	ShowWindow(hDlg, SW_SHOW);
	UpdateWindow(hDlg);
	SetForegroundWindow(hDlg);

	MSG msg;
	while (!state.done && GetMessage(&msg, NULL, 0, 0) > 0)
	{
		if (!IsDialogMessage(hDlg, &msg))
		{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
		}
	}

	if (disabledParent)
	{
		EnableWindow(hwndParent, TRUE);
		SetForegroundWindow(hwndParent);
	}
	if (!ghWndAboutDlg && !ghWndBindDlg) ReleaseDarkBgBrush();
	return state.result;
}

void ShowContextMenu(HWND hwnd, POINT pt)
{
	UINT autoStartFlags;
	// Don't touch the registry if running as a portable app
	if (!gbPortable) {
		autoStartFlags = AutoStart(false, false) ? MF_CHECKED : MF_UNCHECKED;
	} else {
		autoStartFlags = MF_UNCHECKED | MF_GRAYED;
	}

	HMENU hMenu = CreatePopupMenu();
	AppendMenu(hMenu, MF_STRING, IDM_TOGGLE, TEXT("切换深色/浅色模式(&T)\tWin+Shift+D"));
	AppendMenu(hMenu, MF_STRING, IDM_BINDKEY, TEXT("绑定自定义按键(&K)..."));
	AppendMenu(hMenu, MF_SEPARATOR, 0, TEXT("Separator"));
	AppendMenu(hMenu, MF_STRING | autoStartFlags, IDM_AUTOSTART, TEXT("开机自启(&S)"));
	AppendMenu(hMenu, MF_STRING, IDM_DEBUG, TEXT("保存调试信息(&D)..."));
	AppendMenu(hMenu, MF_STRING, IDM_ABOUT, TEXT("关于(&A)"));
	AppendMenu(hMenu, MF_SEPARATOR, 0, TEXT("Separator"));
	AppendMenu(hMenu, MF_STRING, IDM_EXIT, TEXT("退出(&X)"));
	SetMenuDefaultItem(hMenu, IDM_TOGGLE, FALSE);
	SetForegroundWindow(hwnd);
	UINT uFlags = TPM_RIGHTBUTTON;
	if (GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0)
	{
		uFlags |= TPM_RIGHTALIGN;
	}
	else
	{
		uFlags |= TPM_LEFTALIGN;
	}
	// 在弹出菜单前刷新主题，确保原生菜单跟随系统深浅色
	ApplyPreferredAppMode();
	SetForegroundWindow(hwnd); 	// for correct popup tracking
	TrackPopupMenuEx(hMenu, uFlags, pt.x, pt.y, hwnd, NULL);
	DestroyMenu(hMenu);
}

BOOL HasExistingInstance(void)
{
	if (ghStartEvent)
	{
		CloseHandle(ghStartEvent);
		ghStartEvent = NULL;
	}
	ghStartEvent = CreateEvent(NULL, FALSE, FALSE, TEXT("Local\\toggle"));	// Session namespace is ok (does not need to be Global)
	DWORD lastError = GetLastError();
	if (ghStartEvent && !lastError)
	{
		// We are the first instance (hold on to the event, it will only be released when the process ends)
		_ftprintf(stderr, TEXT("INSTANCE: No other instance found.\n"));
		return FALSE;
	}
	else if (ghStartEvent && lastError == ERROR_ALREADY_EXISTS)
	{
		// There is another instance running
		_ftprintf(stderr, TEXT("INSTANCE: Another instance found.\n"));
		//CloseHandle(ghStartEvent);
		//ghStartEvent = NULL;
		return TRUE;
	}
	else
	{
		// Otherwise, fail safe and assume not already running
		_ftprintf(stderr, TEXT("INSTANCE: Problem finding instance.\n"));
		return FALSE;
	}
}

HFONT hDlgFont = NULL;

void HideWindow(void)
{
	ShowWindow(ghWndMain, SW_HIDE);
}

void StartExit(void)
{
	gbExiting = TRUE;
	if (ghStartEvent)
	{
		CloseHandle(ghStartEvent);
		ghStartEvent = NULL;
	}
	PostMessage(ghWndMain, WM_CLOSE, 0, 0);
}

typedef struct {
	HWND hSelf;
	HWND hFound;
} FindOldInstanceCtx;

static BOOL CALLBACK FindOldInstanceProc(HWND hWnd, LPARAM lParam)
{
	FindOldInstanceCtx *ctx = (FindOldInstanceCtx *)lParam;
	if (!hWnd || hWnd == ctx->hSelf) return TRUE;

	TCHAR szClass[128] = TEXT("");
	if (GetClassName(hWnd, szClass, (int)(sizeof(szClass) / sizeof(szClass[0]))) > 0)
	{
		if (_tcscmp(szClass, TITLE) == 0 || _tcscmp(szClass, TEXT("Toggle Dark/Light Mode")) == 0)
		{
			ctx->hFound = hWnd;
			return FALSE;
		}
	}
	return TRUE;
}

static BOOL ReplaceExistingInstance(HWND hSelf)
{
	FindOldInstanceCtx ctx = { hSelf, NULL };
	EnumWindows(FindOldInstanceProc, (LPARAM)&ctx);
	if (!ctx.hFound) return FALSE;

	DWORD dwPid = 0;
	GetWindowThreadProcessId(ctx.hFound, &dwPid);
	if (dwPid == 0 || dwPid == GetCurrentProcessId()) return FALSE;

	_tprintf(TEXT("INSTANCE: 发现旧实例 (PID=%lu)，正在请求其优雅退出...\n"), (unsigned long)dwPid);

	HANDLE hProc = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, dwPid);
	// 旧版与新版均在 WM_ENDSESSION 中调用 StartExit()，可自动清理托盘图标并退出
	PostMessage(ctx.hFound, WM_ENDSESSION, TRUE, 0);

	if (hProc)
	{
		DWORD waitRes = WaitForSingleObject(hProc, 1500);
		if (waitRes == WAIT_TIMEOUT)
		{
			_tprintf(TEXT("INSTANCE: 旧实例未及时响应，正在强制结束 (PID=%lu)...\n"), (unsigned long)dwPid);
			TerminateProcess(hProc, 0);
			WaitForSingleObject(hProc, 1000);
		}
		CloseHandle(hProc);
	}
	else
	{
		Sleep(300);
	}

	return TRUE;
}

void Startup(HWND hWnd)
{
	_tprintf(TEXT("Startup...\n"));

	ghWndMain = hWnd;

	if (!gbAllowDuplicate && !gbImmediatelyExit)
	{
		if (HasExistingInstance())
		{
			ReplaceExistingInstance(hWnd);
			// 等待旧实例释放命名事件后重新获取单实例锁
			for (int attempt = 0; attempt < 5; attempt++)
			{
				if (!HasExistingInstance()) break;
				Sleep(100);
			}
		}
	}

	if (!gbImmediatelyExit)
	{
		AddNotificationIcon(ghWndMain);
	}

	if (gbImmediatelyExit) StartExit();
}

static void StopBroadcastThread(void);

void Shutdown(void)
{
	_tprintf(TEXT("Shutdown()...\n"));
	StopBroadcastThread();
	if (ghDarkBgBrush)
	{
		DeleteObject(ghDarkBgBrush);
		ghDarkBgBrush = NULL;
	}
	DeleteNotificationIcon();
	_tprintf(TEXT("...END: Shutdown()\n"));
}

int IsLight(void)
{
	HKEY hKeyMain = HKEY_CURRENT_USER;
	const TCHAR *subKey = TEXT("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize");
	const TCHAR *valueApps = TEXT("AppsUseLightTheme");
	const TCHAR *valueSystem = TEXT("SystemUsesLightTheme");

	DWORD dwData = (DWORD)-1;
	DWORD cbData = sizeof(dwData);
	// 优先按 AppsUseLightTheme 判断：浅色自定义模式（深色任务栏+浅色应用）仍识别为浅色侧
	LSTATUS lErrorCode = RegGetValue(hKeyMain, subKey, valueApps, RRF_RT_REG_DWORD, NULL, &dwData, &cbData);
	if (lErrorCode != ERROR_SUCCESS || (dwData != 0 && dwData != 1))
	{
		cbData = sizeof(dwData);
		lErrorCode = RegGetValue(hKeyMain, subKey, valueSystem, RRF_RT_REG_DWORD, NULL, &dwData, &cbData);
	}
	if (lErrorCode == ERROR_SUCCESS && (dwData == 0 || dwData == 1))
	{
		return (int)dwData;	// 1=light, 0=dark
	}
	return -1;	// error
}

// Data for sending messages to specific windows
typedef struct {
	UINT msg;
	WPARAM wParam;
	LPARAM lParam;
	TCHAR *className;
	TCHAR *classNameAlt;
	UINT count;
} send_message_t;

BOOL CALLBACK SendEnumWindowsProc(HWND hWnd, LPARAM lParam) 
{
	send_message_t *msgData = (send_message_t *)lParam;
	if (!hWnd) return TRUE;

	// Filter by class name
	if (msgData->className != NULL || msgData->classNameAlt != NULL)
	{
		TCHAR szClassName[256];
		GetClassName(hWnd, szClassName, sizeof(szClassName) / sizeof(szClassName[0]));

		BOOL match = false;
		if (msgData->className != NULL && _tcscmp(szClassName, msgData->className) == 0) match = true;
		if (msgData->classNameAlt != NULL && _tcscmp(szClassName, msgData->classNameAlt) == 0) match = true;

		if (!match) return TRUE;
	}

	SendMessageTimeout(hWnd, msgData->msg, msgData->wParam, msgData->lParam, SMTO_ABORTIFHUNG, 500, NULL);
	msgData->count++;
	return TRUE;
}

// Send a message just to non-primary display taskbars (which seem a bit troublesome...)
UINT SendToTaskbar(UINT msg, WPARAM wParam, LPARAM lParam)
{
	send_message_t msgData = {0};
	msgData.msg = msg;
	msgData.wParam = wParam;
	msgData.lParam = lParam;
	msgData.className = (TCHAR *)&TEXT("Shell_TrayWnd");
	msgData.classNameAlt = (TCHAR *)&TEXT("Shell_SecondaryTrayWnd");
	msgData.count = 0;
	BOOL result = EnumWindows(SendEnumWindowsProc, (LPARAM)&msgData);
	if (!result) return 0;
	return (UINT)msgData.count;
}

// 异步主题广播线程：主线程只写注册表并唤醒事件，彻底消除连点卡顿与吞次数
static HANDLE ghBroadcastEvent = NULL;
static HANDLE ghBroadcastThread = NULL;
static volatile LONG gBroadcastSeq = 0;
static volatile LONG gBroadcastStop = 0;

static void BroadcastThemeChangeSync(void)
{
	// 直接通知主任务栏与副屏任务栏（带超时保护，不卡死）
	UINT countSC = SendToTaskbar(WM_SETTINGCHANGE, 0, (LPARAM)TEXT("ImmersiveColorSet"));
	_tprintf(TEXT("SendToTaskbar(WM_SETTINGCHANGE): %d\n"), countSC);

	// 第一次广播：通知资源管理器等应用
	SendMessageTimeout(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)TEXT("ImmersiveColorSet"), SMTO_ABORTIFHUNG, 1000, NULL);

	// 第二次广播：确保任务管理器等窗口也同步刷新
	SendMessageTimeout(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)TEXT("ImmersiveColorSet"), SMTO_ABORTIFHUNG, 1000, NULL);
}

static DWORD WINAPI BroadcastThreadProc(LPVOID lpParam)
{
	(void)lpParam;
	LONG lastHandledSeq = 0;

	while (InterlockedCompareExchange(&gBroadcastStop, 0, 0) == 0)
	{
		WaitForSingleObject(ghBroadcastEvent, INFINITE);
		if (InterlockedCompareExchange(&gBroadcastStop, 0, 0) != 0) break;

		for (;;)
		{
			LONG targetSeq = InterlockedCompareExchange(&gBroadcastSeq, 0, 0);
			if (targetSeq == lastHandledSeq) break;
			if (InterlockedCompareExchange(&gBroadcastStop, 0, 0) != 0) break;

			lastHandledSeq = targetSeq;
			BroadcastThemeChangeSync();
		}
		// 一批广播结束后归还多余工作集内存
		TrimProcessMemory();
	}
	return 0;
}

static void StopBroadcastThread(void)
{
	if (!ghBroadcastThread) return;
	InterlockedExchange(&gBroadcastStop, 1);
	if (ghBroadcastEvent) SetEvent(ghBroadcastEvent);
	WaitForSingleObject(ghBroadcastThread, 2000);
	CloseHandle(ghBroadcastThread);
	ghBroadcastThread = NULL;
	if (ghBroadcastEvent)
	{
		CloseHandle(ghBroadcastEvent);
		ghBroadcastEvent = NULL;
	}
}

static void TriggerAsyncThemeBroadcast(void)
{
	if (!ghBroadcastEvent)
	{
		InterlockedExchange(&gBroadcastStop, 0);
		ghBroadcastEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
		if (!ghBroadcastEvent)
		{
			BroadcastThemeChangeSync();
			return;
		}
		ghBroadcastThread = CreateThread(NULL, 0, BroadcastThreadProc, NULL, 0, NULL);
		if (!ghBroadcastThread)
		{
			CloseHandle(ghBroadcastEvent);
			ghBroadcastEvent = NULL;
			BroadcastThemeChangeSync();
			return;
		}
	}

	InterlockedIncrement(&gBroadcastSeq);
	SetEvent(ghBroadcastEvent);
}

BOOL SetLightDark(DWORD light)
{
	HKEY hKeyMain = HKEY_CURRENT_USER;
	const TCHAR *subKey = TEXT("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize");
	const TCHAR *valueSystem = TEXT("SystemUsesLightTheme");
	const TCHAR *valueApps = TEXT("AppsUseLightTheme");
	const TCHAR *valueColorPrevalence = TEXT("ColorPrevalence");

	LoadThemeSnapshots();

	// 读取切换前的完整状态，用于双向快照保存（支持自定义浅色与自定义深色）
	DWORD curSys = light ? 0 : 1;
	DWORD curApps = light ? 0 : 1;
	DWORD curPrev = 0;
	DWORD cb = sizeof(DWORD);
	BOOL hasCurSys = (RegGetValue(hKeyMain, subKey, valueSystem, RRF_RT_REG_DWORD, NULL, &curSys, &cb) == ERROR_SUCCESS);
	cb = sizeof(DWORD);
	BOOL hasCurApps = (RegGetValue(hKeyMain, subKey, valueApps, RRF_RT_REG_DWORD, NULL, &curApps, &cb) == ERROR_SUCCESS);
	cb = sizeof(DWORD);
	BOOL hasCurPrev = (RegGetValue(hKeyMain, subKey, valueColorPrevalence, RRF_RT_REG_DWORD, NULL, &curPrev, &cb) == ERROR_SUCCESS);

	if (hasCurSys && hasCurApps)
	{
		ThemeSnapshot curSnap = { TRUE, curSys ? 1U : 0U, curApps ? 1U : 0U, (hasCurPrev && curPrev) ? 1U : 0U };
		if (light)
		{
			// 当前在深色侧 -> 切去浅色前仅在确实是纯深色（sys=0, apps=0）时保存深色主题色偏好
			if (curSnap.appsLight == 0 && curSnap.systemLight == 0)
			{
				SanitizeThemeSnapshot(FALSE, &curSnap);
				if (!gDarkSnapshot.valid ||
					gDarkSnapshot.systemLight != curSnap.systemLight ||
					gDarkSnapshot.appsLight != curSnap.appsLight ||
					gDarkSnapshot.colorPrevalence != curSnap.colorPrevalence)
				{
					gDarkSnapshot = curSnap;
					SaveThemeSnapshot(FALSE, &gDarkSnapshot);
				}
			}
		}
		else
		{
			// 当前在浅色侧 -> 切去深色前保存浅色快照，并强制清洗（浅色任务栏不允许带主题色）
			if (curSnap.appsLight == 1)
			{
				SanitizeThemeSnapshot(TRUE, &curSnap);
				if (!gLightSnapshot.valid ||
					gLightSnapshot.systemLight != curSnap.systemLight ||
					gLightSnapshot.appsLight != curSnap.appsLight ||
					gLightSnapshot.colorPrevalence != curSnap.colorPrevalence)
				{
					gLightSnapshot = curSnap;
					SaveThemeSnapshot(TRUE, &gLightSnapshot);
				}
			}
		}
	}

	ThemeSnapshot target = light ? gLightSnapshot : gDarkSnapshot;
	SanitizeThemeSnapshot(light ? TRUE : FALSE, &target);

	HKEY hKey = NULL;
	LSTATUS lErrorCode = RegOpenKeyEx(hKeyMain, subKey, 0, KEY_SET_VALUE, &hKey);
	if (lErrorCode != ERROR_SUCCESS)
	{
		_tprintf(TEXT("ERROR: RegOpenKeyEx() failed (%d): %ls\n"), lErrorCode, subKey);
		return FALSE;
	}

	lErrorCode = RegSetValueEx(hKey, valueSystem, 0, REG_DWORD, (const BYTE *)&target.systemLight, sizeof(target.systemLight));
	if (lErrorCode != ERROR_SUCCESS)
	{
		_tprintf(TEXT("ERROR: RegSetValueEx() failed (%d): %ls - %ls\n"), lErrorCode, subKey, valueSystem);
		RegCloseKey(hKey);
		return FALSE;
	}

	lErrorCode = RegSetValueEx(hKey, valueApps, 0, REG_DWORD, (const BYTE *)&target.appsLight, sizeof(target.appsLight));
	if (lErrorCode != ERROR_SUCCESS)
	{
		_tprintf(TEXT("ERROR: RegSetValueEx() failed (%d): %ls - %ls\n"), lErrorCode, subKey, valueApps);
		RegCloseKey(hKey);
		return FALSE;
	}

	// 兼容旧状态变量
	gSavedColorPrevalence = target.colorPrevalence;
	gbSavedColorPrevalenceValid = TRUE;
	lErrorCode = RegSetValueEx(hKey, valueColorPrevalence, 0, REG_DWORD, (const BYTE *)&target.colorPrevalence, sizeof(target.colorPrevalence));
	if (lErrorCode != ERROR_SUCCESS)
	{
		_tprintf(TEXT("ERROR: RegSetValueEx() failed (%d): %ls - %ls\n"), lErrorCode, subKey, valueColorPrevalence);
		RegCloseKey(hKey);
		return FALSE;
	}

	RegCloseKey(hKey);

	// 命令行立即退出模式需同步广播；常规驻留模式走异步后台线程，主线程零阻塞
	if (gbImmediatelyExit)
	{
		BroadcastThemeChangeSync();
	}
	else
	{
		TriggerAsyncThemeBroadcast();
	}

	// // Broadcast WM_THEMECHANGED
	// {
	// 	HWND hWnd = HWND_BROADCAST;
	// 	UINT msg = WM_THEMECHANGED;
	// 	WPARAM wParam = 0;
	// 	LPARAM lParam = 0;
	// 	SendMessageTimeout(hWnd, msg, wParam, lParam, SMTO_ABORTIFHUNG, 5000, NULL);
	// }

	// // Broadcast WM_SYSCOLORCHANGE
	// {
	// 	HWND hWnd = HWND_BROADCAST;
	// 	UINT msg = WM_SYSCOLORCHANGE;
	// 	WPARAM wParam = 0;
	// 	LPARAM lParam = 0;
	// 	SendMessageTimeout(hWnd, msg, wParam, lParam, SMTO_ABORTIFHUNG, 5000, NULL);
	// }

	// WM_DWMCOMPOSITIONCHANGED


	// TODO: If occasional File Explorer glitches remain, consider these:

	// #include <shlobj.h>
	
	// SHCNE_ASSOCCHANGED (SHCNF_IDLIST=0x00000000)
	//SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL); 

	// SHCNE_ALLEVENTS
	//SHChangeNotify(SHCNE_ALLEVENTS, 0, NULL, NULL); 

	// // Broadcast WM_PAINT
	// {
	// 	long res = BroadcastSystemMessageEx(BSF_POSTMESSAGE, NULL, WM_PAINT, 0, 0, NULL); // BSF_POSTMESSAGE / BSF_SENDNOTIFYMESSAGE
	// 	if (res <= 0) {
	// 		_tprintf(TEXT("ERROR: BroadcastSystemMessageEx() WM_PAINT failed (0x%x / 0x%x)\n"), res, GetLastError());
	// 	}
	// }

	return TRUE;
}

void ToggleDarkLight(BOOL notify)
{
	_tprintf(TEXT("ToggleDarkLight()...\n"));
	int isLight = IsLight();
	if (isLight == 0)		// dark -> light
	{
		_tprintf(TEXT("...isLight=FALSE, setting: light\n"));
		if (SetLightDark(1) && notify) Notify(TEXT("已切换到浅色模式。"));
	}
	else if (isLight == 1)	// light -> dark
	{
		_tprintf(TEXT("...isLight=TRUE, setting: dark\n"));
		if (SetLightDark(0) && notify) Notify(TEXT("已切换到深色模式。"));
	}
	else
	{
		_tprintf(TEXT("...isLight=error\n"));
	}
	_tprintf(TEXT("...END: ToggleDarkLight()\n"));
}

void DumpDebug(FILE *file)
{
	TCHAR iniPath[MAX_PATH] = TEXT("");
	TCHAR bindText[256] = TEXT("");
	GetConfigIniPath(iniPath, sizeof(iniPath) / sizeof(iniPath[0]));
	FormatKeyBinding(&gKeyBinding, bindText, sizeof(bindText) / sizeof(bindText[0]));

	_ftprintf(file, TEXT("Version=%d.%d.%d.%d\n"), gVersion[0], gVersion[1], gVersion[2], gVersion[3]);
	_ftprintf(file, TEXT("ConfigIniPath=%s\n"), iniPath);
	_ftprintf(file, TEXT("IsLight=%d\n"), IsLight());
	{
		const TCHAR *pKey = TEXT("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize");
		DWORD sysL = (DWORD)-1, appsL = (DWORD)-1, prev = (DWORD)-1;
		DWORD cb = sizeof(DWORD);
		RegGetValue(HKEY_CURRENT_USER, pKey, TEXT("SystemUsesLightTheme"), RRF_RT_REG_DWORD, NULL, &sysL, &cb);
		cb = sizeof(DWORD);
		RegGetValue(HKEY_CURRENT_USER, pKey, TEXT("AppsUseLightTheme"), RRF_RT_REG_DWORD, NULL, &appsL, &cb);
		cb = sizeof(DWORD);
		RegGetValue(HKEY_CURRENT_USER, pKey, TEXT("ColorPrevalence"), RRF_RT_REG_DWORD, NULL, &prev, &cb);
		LoadThemeSnapshots();
		_ftprintf(file, TEXT("RegSystemUsesLightTheme=%lu\n"), (unsigned long)sysL);
		_ftprintf(file, TEXT("RegAppsUseLightTheme=%lu\n"), (unsigned long)appsL);
		_ftprintf(file, TEXT("RegColorPrevalence=%lu\n"), (unsigned long)prev);
		_ftprintf(file, TEXT("SnapLight=valid:%d sys:%lu apps:%lu prev:%lu\n"), gLightSnapshot.valid ? 1 : 0, (unsigned long)gLightSnapshot.systemLight, (unsigned long)gLightSnapshot.appsLight, (unsigned long)gLightSnapshot.colorPrevalence);
		_ftprintf(file, TEXT("SnapDark=valid:%d sys:%lu apps:%lu prev:%lu\n"), gDarkSnapshot.valid ? 1 : 0, (unsigned long)gDarkSnapshot.systemLight, (unsigned long)gDarkSnapshot.appsLight, (unsigned long)gDarkSnapshot.colorPrevalence);
	}
	_ftprintf(file, TEXT("Portable=%d\n"), gbPortable ? 1 : 0);
	_ftprintf(file, TEXT("AutoStart=%d\n"), gbPortable ? 0 : (AutoStart(false, false) ? 1 : 0));
	_ftprintf(file, TEXT("HasConsole=%d\n"), gbHasConsole ? 1 : 0);
	_ftprintf(file, TEXT("CustomKeyBinding=%s\n"), bindText);
	_ftprintf(file, TEXT("CustomKeyType=%u\n"), (unsigned int)gKeyBinding.type);
	if (gKeyBinding.type == BIND_KEYBOARD)
	{
		_ftprintf(file, TEXT("CustomKeyVK=0x%02X\n"), (unsigned int)gKeyBinding.vk);
		_ftprintf(file, TEXT("CustomKeyMakeCode=0x%02X\n"), (unsigned int)gKeyBinding.makeCode);
		_ftprintf(file, TEXT("CustomKeyFlags=0x%02X\n"), (unsigned int)gKeyBinding.keyFlags);
	}
	else if (gKeyBinding.type == BIND_MOUSE)
	{
		_ftprintf(file, TEXT("CustomMouseButtonFlags=0x%04X\n"), (unsigned int)gKeyBinding.mouseButtonFlags);
	}
	else if (gKeyBinding.type == BIND_HID)
	{
		TCHAR hexBuf[MAX_HID_DATA_BYTES * 3 + 4];
		FormatHexBytes(gKeyBinding.data, gKeyBinding.dataLen, hexBuf, sizeof(hexBuf) / sizeof(hexBuf[0]));
		_ftprintf(file, TEXT("CustomHidUsagePage=0x%02X\n"), (unsigned int)gKeyBinding.usagePage);
		_ftprintf(file, TEXT("CustomHidUsage=0x%02X\n"), (unsigned int)gKeyBinding.usage);
		_ftprintf(file, TEXT("CustomHidVID=0x%04X\n"), (unsigned int)gKeyBinding.vendorId);
		_ftprintf(file, TEXT("CustomHidPID=0x%04X\n"), (unsigned int)gKeyBinding.productId);
		_ftprintf(file, TEXT("CustomHidData=[%s]\n"), hexBuf);
	}

	_ftprintf(file, TEXT("RegisteredRawInputCount=%u\n"), gRegisteredRidCount);
	for (UINT i = 0; i < gRegisteredRidCount; i++)
	{
		_ftprintf(file, TEXT("RegisteredRawInput[%u]=UP:0x%02X U:0x%02X Flags:0x%08X\n"),
			i,
			(unsigned int)gRegisteredRids[i].usUsagePage,
			(unsigned int)gRegisteredRids[i].usUsage,
			(unsigned int)gRegisteredRids[i].dwFlags);
	}

	UINT numDevices = 0;
	if (GetRawInputDeviceList(NULL, &numDevices, sizeof(RAWINPUTDEVICELIST)) == 0 && numDevices > 0)
	{
		PRAWINPUTDEVICELIST pDevices = (PRAWINPUTDEVICELIST)malloc(numDevices * sizeof(RAWINPUTDEVICELIST));
		if (pDevices)
		{
			if (GetRawInputDeviceList(pDevices, &numDevices, sizeof(RAWINPUTDEVICELIST)) != (UINT)-1)
			{
				_ftprintf(file, TEXT("SystemRawInputDeviceCount=%u\n"), numDevices);
				for (UINT i = 0; i < numDevices; i++)
				{
					if (pDevices[i].dwType != RIM_TYPEHID) continue;
					RID_DEVICE_INFO info;
					UINT infoSize = sizeof(info);
					info.cbSize = sizeof(info);
					if (GetRawInputDeviceInfo(pDevices[i].hDevice, RIDI_DEVICEINFO, &info, &infoSize) != (UINT)-1)
					{
						_ftprintf(file, TEXT("SystemHID[%u]=UP:0x%02X U:0x%02X VID:0x%04X PID:0x%04X\n"),
							i,
							(unsigned int)info.hid.usUsagePage,
							(unsigned int)info.hid.usUsage,
							(unsigned int)info.hid.dwVendorId,
							(unsigned int)info.hid.dwProductId);
					}
				}
			}
			free(pDevices);
		}
	}
}

// 使用现代 COM IFileSaveDialog 保存调试信息（替代 Win95 风格的 GetSaveFileName）
static void ShowModernSaveDebugDialog(HWND hwnd)
{
	TCHAR szFileName[MAX_PATH] = TEXT("");
	time_t now;
	time(&now);
	struct tm *local = localtime(&now);
	_sntprintf(szFileName, sizeof(szFileName) / sizeof(szFileName[0]),
		TEXT("" TITLE_SAFE "_%04d-%02d-%02d_%02d-%02d-%02d.txt"),
		local->tm_year + 1900, local->tm_mon + 1, local->tm_mday,
		local->tm_hour, local->tm_min, local->tm_sec);

	IFileSaveDialog *pDialog = NULL;
	HRESULT hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_ALL, &IID_IFileSaveDialog, (void **)&pDialog);
	if (FAILED(hr) || !pDialog) return;

	COMDLG_FILTERSPEC filters[] = {
		{ L"文本文件 (*.txt)", L"*.txt" },
		{ L"所有文件 (*.*)", L"*.*" },
	};
	DWORD dwOptions = 0;
	IFileSaveDialog_GetOptions(pDialog, &dwOptions);
	IFileSaveDialog_SetOptions(pDialog, dwOptions | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
	IFileSaveDialog_SetFileTypes(pDialog, 2, filters);
	IFileSaveDialog_SetDefaultExtension(pDialog, L"txt");
	IFileSaveDialog_SetFileName(pDialog, szFileName);
	IFileSaveDialog_SetTitle(pDialog, TITLE);

	TCHAR szTempDir[MAX_PATH] = TEXT("");
	DWORD tempLen = GetTempPath(MAX_PATH, szTempDir);
	if (tempLen > 0 && tempLen < MAX_PATH)
	{
		IShellItem *pFolder = NULL;
		if (SUCCEEDED(SHCreateItemFromParsingName(szTempDir, NULL, &IID_IShellItem, (void **)&pFolder)) && pFolder)
		{
			IFileSaveDialog_SetDefaultFolder(pDialog, pFolder);
			IShellItem_Release(pFolder);
		}
	}

	hr = IFileSaveDialog_Show(pDialog, hwnd);
	if (SUCCEEDED(hr))
	{
		IShellItem *pItem = NULL;
		if (SUCCEEDED(IFileSaveDialog_GetResult(pDialog, &pItem)) && pItem)
		{
			PWSTR pszPath = NULL;
			if (SUCCEEDED(IShellItem_GetDisplayName(pItem, SIGDN_FILESYSPATH, &pszPath)) && pszPath)
			{
				FILE *file = _tfopen(pszPath, TEXT("w"));
				if (file)
				{
					DumpDebug(file);
					fclose(file);
					ShellExecute(NULL, TEXT("open"), pszPath, NULL, NULL, SW_SHOW);
				}
				CoTaskMemFree(pszPath);
			}
			IShellItem_Release(pItem);
		}
	}
	IFileSaveDialog_Release(pDialog);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_CREATE:
		Startup(hwnd);
		break;

	case WM_ACTIVATE:
		if (wParam == WA_INACTIVE) HideWindow();
		break;

	case WM_INPUT:
		HandleRawInput(hwnd, lParam);
		return 0;

	case WM_HOTKEY:
	{
		if (wParam == HOT_KEY_ID)
		{
			ToggleDarkLight(TRUE);

			// Remove any repeated WM_HOTKEY messages from the window queue
			MSG m;
			while (PeekMessage(&m, hwnd, WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) { ; }

			return 0;
		}
	}


	case WM_COMMAND:
		{
			int const wmId = LOWORD(wParam);
			switch (wmId)
			{
			case IDM_TOGGLE:
				{
					// POINT mouse;
					// GetCursorPos(&mouse);
					// OpenWindow(mouse.x, mouse.y);
					ToggleDarkLight(TRUE);
				}
				break;
			case IDM_BINDKEY:
				ShowBindKeyDialog(hwnd);
				break;
			case IDM_AUTOSTART:
				if (AutoStart(false, false))
				{
					// Is auto-starting, remove
					AutoStart(true, false);
				}
				else
				{
					// Is not auto-starting, add
					AutoStart(true, true);
				}
				break;
			case IDM_DEBUG:
				ShowModernSaveDebugDialog(hwnd);
				TrimProcessMemory();
				break;
			case IDM_ABOUT:
				ShowAboutDialog(hwnd);
				break;
			case IDM_EXIT:
				StartExit();
				break;
			default:
				return DefWindowProc(hwnd, message, wParam, lParam);
			}
		}
		break;

	case WMAPP_NOTIFYCALLBACK:
		switch (LOWORD(lParam))
		{
		case NIN_SELECT:
			{
				// POINT mouse;
				// mouse.x = LOWORD(wParam);
				// mouse.y = HIWORD(wParam);
				// OpenWindow(mouse.x, mouse.y);
				ToggleDarkLight(TRUE);
			}
			break;

		case WM_RBUTTONUP:		// If not using NOTIFYICON_VERSION_4 ?
		case WM_CONTEXTMENU:
			{
				POINT const pt = { LOWORD(wParam), HIWORD(wParam) };
				ShowContextMenu(hwnd, pt);
			}
			break;
		}
		break;

	case WM_ENDSESSION:
		StartExit();
		break;

	case WM_CLOSE:
		if (gbExiting && hwnd == ghWndMain)
		{
			DestroyWindow(hwnd);
		}
		else
		{
			ShowWindow(hwnd, SW_HIDE);
		}
		break;

	case WM_DESTROY:
		Shutdown();
		PostQuitMessage(0);
		break;

	default:
		return DefWindowProc(hwnd, message, wParam, lParam);
	}
	return 0;
}

void done(EXCEPTION_POINTERS *exceptionInfo)
{
	if (exceptionInfo)
	{
		TCHAR msg[512] = TEXT("");
		_sntprintf(msg, sizeof(msg) / sizeof(msg[0]), TEXT("错误：发生未处理的异常。"));
		// [/CONSOLE:<ATTACH|CREATE|ATTACH-CREATE>]*  (* only as first parameter)
		if (gbHasConsole)
		{
			_tprintf(msg);
		}
		MessageBox(NULL, msg, TITLE, MB_OK | MB_ICONERROR);
	}
	_tprintf(TEXT("DONE.\n"));
}

void finish(void)
{
	_tprintf(TEXT("END: Application ended.\n"));
	done(NULL);
}

LONG WINAPI UnhandledException(EXCEPTION_POINTERS *exceptionInfo)
{
	_tprintf(TEXT("END: Unhandled exception.\n"));
	done(exceptionInfo);
	return EXCEPTION_EXECUTE_HANDLER; // EXCEPTION_EXECUTE_HANDLER; // EXCEPTION_CONTINUE_SEARCH;
}

void SignalHandler(int signal)
{
	_tprintf(TEXT("END: Received signal: %d\n"), signal);
	//if (signal == SIGABRT)
	done(NULL);
}

BOOL WINAPI consoleHandler(DWORD signal)
{
	_tprintf(TEXT("END: Received console control event: %u\n"), (unsigned int)signal);
	//if (signal == CTRL_C_EVENT)
	done(NULL);
	return FALSE;
}

int run(int argc, TCHAR *argv[], HINSTANCE hInstance, BOOL hasConsole)
{
	_ftprintf(stderr, TEXT("run()\n"));

	ghInstance = hInstance;
	gbHasConsole = hasConsole;

	if (gbHasConsole)
	{
		SetConsoleCtrlHandler(consoleHandler, TRUE);
	}
	signal(SIGABRT, SignalHandler);
	SetUnhandledExceptionFilter(UnhandledException);
	atexit(finish);

	// Get module filename
	TCHAR szModuleFileName[MAX_PATH] = {0};
	GetModuleFileName(NULL, szModuleFileName, sizeof(szModuleFileName) / sizeof(szModuleFileName[0]));

	// Detect if the executable is named as a "PortableApps"-compatible ".paf.exe" -- ensure no registry changes, no check for updates, etc.
	if (_tcslen(szModuleFileName) > 8)
	{
		if (_tcsicmp(szModuleFileName + _tcslen(szModuleFileName) - 8, TEXT(".paf.exe")) == 0)
		{
			gbPortable = TRUE;
		}
	}

	// Get module version
	DWORD dwVerHandle = 0;
	DWORD dwVerLen = GetFileVersionInfoSize(szModuleFileName, &dwVerHandle);
	if (dwVerLen > 0)
	{
		LPVOID verData = malloc(dwVerLen);
		if (GetFileVersionInfo(szModuleFileName, dwVerHandle, dwVerLen, verData))
		{
			VS_FIXEDFILEINFO *pFileInfo = NULL;
			UINT uLenFileInfo = 0;
			if (VerQueryValue(verData, TEXT("\\"), (LPVOID*)&pFileInfo, &uLenFileInfo))
			{
				gVersion[0] = HIWORD(pFileInfo->dwProductVersionMS);	// Major
				gVersion[1] = LOWORD(pFileInfo->dwProductVersionMS);	// Minor
				gVersion[2] = HIWORD(pFileInfo->dwProductVersionLS);	// Patch ('build' in MS version order)
				gVersion[3] = LOWORD(pFileInfo->dwProductVersionLS);	// Build ('revision' in MS version order)
				//_ftprintf(stderr, TEXT("V%u.%u.%u.%u\n"), gVersion[0], gVersion[1], gVersion[2], gVersion[3]);
			}
		}
		free(verData);
	}
	_stprintf(gUserAgent, TEXT("%s/%u.%u.%u.%u\n"), USER_AGENT_BASE, (unsigned int)gVersion[0], (unsigned int)gVersion[1], (unsigned int)gVersion[2], (unsigned int)gVersion[3]);

	BOOL bShowHelp = FALSE;
	BOOL bFromHandoff = FALSE;
	BOOL bNoInstall = FALSE;
	int positional = 0;
	int errors = 0;

	for (int i = 0; i < argc; i++)  
	{
		if (_tcsicmp(argv[i], TEXT("/?")) == 0) { bShowHelp = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/HELP")) == 0) { bShowHelp = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("--help")) == 0) { bShowHelp = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/AUTOSTART")) == 0) { gbAutoStart = TRUE; gbNotify = FALSE; }	// Don't notify when auto-starting
		else if (_tcsicmp(argv[i], TEXT("/NOTIFY")) == 0) { gbNotify = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/NONOTIFY")) == 0) { gbNotify = FALSE; }
		else if (_tcsicmp(argv[i], TEXT("/PORTABLE")) == 0) { gbPortable = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/NOPORTABLE")) == 0) { gbPortable = FALSE; }	// Allow override
		else if (_tcsicmp(argv[i], TEXT("/ALLOWDUPLICATE")) == 0) { gbAllowDuplicate = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/FROM_HANDOFF")) == 0) { bFromHandoff = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/NOINSTALL")) == 0) { bNoInstall = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/EXIT")) == 0) { gbImmediatelyExit = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/DARK")) == 0) { gbSetLight = FALSE; gbSetDark = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/LIGHT")) == 0) { gbSetLight = TRUE; gbSetDark = FALSE; }
		else if (_tcsicmp(argv[i], TEXT("/TOGGLE")) == 0) { gbSetLight = TRUE; gbSetDark = TRUE; }
		else if (_tcsicmp(argv[i], TEXT("/QUERY")) == 0) { gbQuery = TRUE; gbImmediatelyExit = TRUE; }
		
		else if (argv[i][0] == '/') 
		{
			_ftprintf(stderr, TEXT("ERROR: Unexpected parameter: %s\n"), argv[i]);
			errors++;
		} 
		else 
		{
			/*
			if (positional == 0)
			{
				argv[i];
			} 
			else
			*/
			{
				_ftprintf(stderr, TEXT("ERROR: Unexpected positional parameter: %s\n"), argv[i]);
				errors++;
			}
			positional++;
		}
	}

	if (gbPortable)
	{
		_ftprintf(stdout, TEXT("NOTE: Running as a portable app.\n"));
	}

	if (errors)
	{
		_ftprintf(stderr, TEXT("ERROR: %d parameter error(s).\n"), errors);
		bShowHelp = true;
	}

	if (bShowHelp) 
	{
		TCHAR msg[512] = TEXT("");
		_sntprintf(msg, sizeof(msg) / sizeof(msg[0]), TEXT("%s V%d.%d.%d " COPYRIGHT_NAME ", " COPYRIGHT_YEAR "。\n\n参数：[/LIGHT|/DARK|/TOGGLE] [/EXIT]\n\n"), TITLE, gVersion[0], gVersion[1], gVersion[2]);
		// [/CONSOLE:<ATTACH|CREATE|ATTACH-CREATE>]*  (* only as first parameter)
		if (gbHasConsole)
		{
			_tprintf(msg);
		}
		else
		{
			MessageBox(NULL, msg, TITLE, MB_OK | MB_ICONERROR);
		}
		return -1;
	}

	// 常规双击启动时：若不在用户目录则复制覆盖并无缝移交运行（命令行/调试/便携显式参数除外）
	if (!gbImmediatelyExit && !gbAllowDuplicate && !gbPortable && !bFromHandoff && !bNoInstall && !gbHasConsole)
	{
		if (TryInstallAndHandoffToUserDir(szModuleFileName))
		{
			return 0;
		}
	}

	// Options to change mode at start (can combine with /EXIT)
	if (gbSetLight || gbSetDark)
	{
		if (gbSetLight && gbSetDark) ToggleDarkLight(FALSE);
		else if (gbSetLight) SetLightDark(1);
		else if (gbSetDark) SetLightDark(0);
	}

	// Initialize COM
	HRESULT hr;
	hr = CoInitializeEx(0, COINIT_MULTITHREADED);
	if (FAILED(hr)) { fprintf(stderr, "ERROR: Failed CoInitializeEx().\n"); return 1; }
	hr = CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
	if (FAILED(hr)) { fprintf(stderr, "ERROR: Failed CoInitializeSecurity().\n"); return 2; }

	// Opportunity to immediately exit before window-specific code
	if (gbImmediatelyExit) {
		return gbQuery ? IsLight() : 0;
	}

	// 初始化原生深色/浅色菜单支持
	ApplyPreferredAppMode();

	// Initialize common controls
	INITCOMMONCONTROLSEX icce = {0};
	icce.dwSize = sizeof(icce);
	icce.dwICC = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
	if (!InitCommonControlsEx(&icce))
	{
		fprintf(stderr, "WARNING: Failed InitCommonControlsEx().\n");
	}

	const TCHAR szWindowClass[] = TITLE;
	WNDCLASSEX wcex = {sizeof(wcex)};
	wcex.style			= CS_HREDRAW | CS_VREDRAW;
	wcex.lpfnWndProc	= WndProc;
	wcex.hInstance		= ghInstance;
	wcex.hIcon			= LoadIcon(ghInstance, TEXT("MAINICON"));
	wcex.hCursor		= LoadCursor(NULL, IDC_ARROW);
	wcex.hbrBackground	= (HBRUSH)(COLOR_WINDOW+1);
	wcex.lpszMenuName	= NULL;
	wcex.lpszClassName	= szWindowClass;
	RegisterClassEx(&wcex);

	TCHAR *szTitle = TITLE;
	DWORD dwStyle = 0; // WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_POPUP | WS_VISIBLE | WS_THICKFRAME
	DWORD dwStyleEx = WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST; // (WS_EX_TOOLWINDOW) & ~(WS_EX_APPWINDOW);

	HWND hWnd = CreateWindowEx(dwStyleEx, szWindowClass, szTitle, dwStyle, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, ghInstance, NULL);

	// Remove caption
	SetWindowLong(hWnd, GWL_STYLE, GetWindowLong(hWnd, GWL_STYLE) & ~(WS_CAPTION));

	// Fix font
	NONCLIENTMETRICS ncm;
	ncm.cbSize = sizeof(ncm);
	SystemParametersInfo(SPI_GETNONCLIENTMETRICS, ncm.cbSize, &ncm, 0);
	hDlgFont = CreateFontIndirect(&(ncm.lfMessageFont));
	SendMessage(hWnd, WM_SETFONT, (WPARAM)hDlgFont, MAKELPARAM(FALSE, 0));

	ghWndMain = hWnd;
	if (!hWnd) { return -1; }

	HideWindow();  // nCmdShow
	
	// Shift+Win+D - Toggle Dark Mode
 	if (!gbImmediatelyExit && !RegisterHotKey(ghWndMain, HOT_KEY_ID, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, (UINT)'D'))
	{
		_ftprintf(stderr, TEXT("ERROR: Problem with RegisterHotKey(): 0x%08x\n"), GetLastError());
	}

	// 加载并按需注册自定义按键的 Raw Input 监听
	if (!gbImmediatelyExit)
	{
		LoadKeyBinding();
		RegisterActiveRawInput(ghWndMain);
		TrimProcessMemory();
	}

	MSG msg;
	while (GetMessage(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	UnregisterAllRawInput();
	UnregisterHotKey(hWnd, HOT_KEY_ID);

	CoUninitialize();

	return 0;
}

// Entry point when compiled with console subsystem
int _tmain(int argc, TCHAR *argv[]) 
{
	HINSTANCE hInstance = (HINSTANCE)GetModuleHandle(NULL);
	return run(argc - 1, argv + 1, hInstance, TRUE);
}

// Entry point when compiled with Windows subsystem
int APIENTRY _tWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPTSTR lpCmdLine, int nCmdShow)
{
	gbSubsystemWindows = TRUE;
	
	int argc = 0;
	TCHAR **argv = CommandLineToArgvW(GetCommandLine(), &argc);	// Must be UNICODE for CommandLineToArgvW()

	BOOL bConsoleAttach = FALSE;
	BOOL bConsoleCreate = FALSE;
	BOOL hasConsole = FALSE;
	int argOffset = 1;
	for (; argc > argOffset; argOffset++)
	{
		if (_tcsicmp(argv[argOffset], TEXT("/CONSOLE:ATTACH")) == 0)
		{
			bConsoleAttach = TRUE;
		}
		else if (_tcsicmp(argv[argOffset], TEXT("/CONSOLE:CREATE")) == 0)
		{
			bConsoleCreate = TRUE;
		}
		else if (_tcsicmp(argv[argOffset], TEXT("/CONSOLE:ATTACH-CREATE")) == 0)
		{
			bConsoleAttach = TRUE;
			bConsoleCreate = TRUE;
		}
		else if (_tcsicmp(argv[argOffset], TEXT("/CONSOLE:DEBUG")) == 0)	// Use existing console
		{
			_dup2(_fileno(stderr), _fileno(stdout));	// stdout to stderr (stops too much interleaving from buffering while debugging)
			fflush(stdout);
			hasConsole = TRUE;
		}
		else	// No more prefix arguments
		{
			//_ftprintf(stderr, TEXT("NOTE: Stopped finding prefix parameters at: %s\n"), argv[argOffset]);
			break;
		}
	}

	if (!hasConsole)
	{
		hasConsole = RedirectIOToConsole(bConsoleAttach, bConsoleCreate);
	}
	return run(argc - argOffset, argv + argOffset, hInstance, hasConsole);
}
