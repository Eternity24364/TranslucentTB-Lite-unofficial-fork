#pragma once
#include "arch.h"
#include <chrono>
#include <member_thunk/page.hpp>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <wil/resource.h>
#include "winrt.hpp"
#include <winrt/WindowsUdk.UI.Shell.h> // this is less evil

#include "config/appearances.hpp"
#include "../dynamicloader.hpp"
#include "../ExplorerHooks/api.hpp"
#include "../ExplorerTAP/api.hpp"
#include "ITaskbarAppearanceService.h"
#include "../windows/messagewindow.hpp"
#include "undoc/user32.hpp"
#include "undoc/uxtheme.hpp"
#include "util/color.hpp"
#include "util/null_terminated_string_view.hpp"
#include "wilx.hpp"
#include "../ProgramLog/error/win32.hpp"
#include "../loadabledll.hpp"

enum class TaskbarType {
	Unknown,
	Classic, // Windows 10
	XAML     // Windows 11 22621+
};

class TaskbarAttributeWorker final : public MessageWindow {
private:
	class AttributeRefresher;
	friend AttributeRefresher;

	struct TaskbarInfo {
		Window TaskbarWindow;
		Window PeekWindow;
	};

	struct MonitorInfo {
		TaskbarInfo Taskbar;
		std::unordered_set<Window> MaximisedWindows;
		std::unordered_set<Window> NormalWindows;
	};

	struct MonitorEnumInfo {
		Window window;
		HMONITOR monitor;
	};

	// future improvements:
	// - better aero peek support: detect current peeked to window and include in calculation
	// - notification for owner changes
	// - notification for extended style changes
	// - notification for property changes: this is what is making the discord window not being correctly accounted for after restoring from tray
	// 	   for some reason it shows itself (which we do capture) and then unsets ITaskList_Deleted (which we don't capture)
	// - handle cases where we dont get EVENT_SYSTEM_FOREGROUND when unminimizing a window
	// - add an option for peek to consider main monitor only or all monitors
	// 	   if yes, should always refresh peek whenever anything changes
	// 	   and need some custom logic to check all monitors

	// The magic function that does the thing
	const PFN_SET_WINDOW_COMPOSITION_ATTRIBUTE SetWindowCompositionAttribute;
	const PFN_SHOULD_SYSTEM_USE_DARK_MODE ShouldSystemUseDarkMode;

	static constexpr UINT_PTR TAP_RETRY_TIMER_ID = 1;
	static constexpr UINT TAP_RETRY_INTERVAL_MS = 2000;
	static constexpr uint8_t MAX_TAP_RETRIES = 5;

	// State
	bool m_TaskViewActive;
	bool m_PeekActive;
	bool m_disableAttributeRefreshReply;
	bool m_ResettingState;
	bool m_ResetStateReentered;
	uint8_t m_TapRetryCount;
	TaskbarType m_TaskbarType;
	std::unordered_map<HMONITOR, MonitorInfo> m_Taskbars;
	std::unordered_set<Window> m_NormalTaskbars;

	// Hooks
	member_thunk::page m_ThunkPage;
	wil::unique_hwineventhook m_PeekUnpeekHook;
	wil::unique_hwineventhook m_CloakUncloakHook;
	wil::unique_hwineventhook m_MinimizeRestoreHook;
	wil::unique_hwineventhook m_ResizeMoveHook;
	wil::unique_hwineventhook m_ShowHideHook;
	wil::unique_hwineventhook m_CreateDestroyHook;
	wil::unique_hwineventhook m_OrderChangeHook;
	wil::unique_hwineventhook m_ParentChangeHook;

	// ShellViewCoordinator
	winrt::WindowsUdk::UI::Shell::ShellViewCoordinator m_TaskViewViewCoordinator;
	winrt::event_token m_TaskViewVisibilityChangedToken;

	// Messages
	std::optional<UINT> m_TaskbarCreatedMessage;
	std::optional<UINT> m_RefreshRequestedMessage;
	std::optional<UINT> m_TaskViewVisibilityChangeMessage;
	std::optional<UINT> m_IsTaskViewOpenedMessage;
	std::optional<UINT> m_ForceRefreshTaskbar;

	// Explorer crash detection
	std::chrono::steady_clock::time_point m_LastExplorerRestart;
	DWORD m_LastExplorerPid;

	// Hook DLL
	LoadableDll m_HookDll;
	PFN_INJECT_EXPLORER_HOOK m_InjectExplorerHook;
	std::vector<wil::unique_hhook> m_Hooks;

	// TAP DLL
	LoadableDll m_TAPDll;
	PFN_INJECT_EXPLORER_TAP m_InjectExplorerTAP;
	winrt::com_ptr<ITaskbarAppearanceService> m_TaskbarService;

	// Other
	bool m_IsWindows11;

	// Type aliases
	using taskbar_iterator = decltype(m_Taskbars)::iterator;

	// Callbacks
	template<DWORD insert, DWORD remove>
	void CALLBACK WindowInsertRemove(DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);

	void CALLBACK OnAeroPeekEnterExit(DWORD event, HWND, LONG, LONG, DWORD, DWORD);
	void CALLBACK OnWindowStateChange(DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
	void CALLBACK OnWindowCreateDestroy(DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
	void CALLBACK OnWindowOrderChange(DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
	void OnTaskViewVisibilityChange(bool state);
	void OnForceRefreshTaskbar(Window taskbar);
	LRESULT OnSystemSettingsChange(UINT uiAction);
	LRESULT OnRequestAttributeRefresh(LPARAM lParam);
	LRESULT MessageHandler(UINT uMsg, WPARAM wParam, LPARAM lParam) override;

	// Appearance
	TaskbarAppearance GetAppearance(taskbar_iterator taskbar) const;

	// Attribute
	void ShowAeroPeekButton(const TaskbarInfo &taskbar, bool show);
	void SetAttribute(taskbar_iterator taskbar, TaskbarAppearance config);
	void RefreshAttribute(taskbar_iterator taskbar);
	void RefreshAllAttributes();

	// Log
	static void LogWindowInsertion(const std::pair<std::unordered_set<Window>::iterator, bool> &result, std::wstring_view state, HMONITOR mon);
	static void LogWindowRemoval(std::wstring_view state, Window window, HMONITOR mon);
	static void LogWindowRemovalDestroyed(std::wstring_view state, Window window, HMONITOR mon);

	// State
	void InsertWindow(Window window, bool refresh);

	template<void(*logger)(std::wstring_view, Window, HMONITOR) = LogWindowRemoval>
	void RemoveWindow(Window window, taskbar_iterator it, AttributeRefresher &refresher);

	// Other
	static bool SetNewWindowExStyle(Window wnd, LONG_PTR oldStyle, LONG_PTR newStyle);
	static std::wstring DumpWindow(Window window);
	void CreateTaskViewManager();
	void UnregisterTaskViewCallbacks() noexcept;
	void ScheduleTapRetry();
	void CancelTapRetry() noexcept;
	WINEVENTPROC CreateThunk(void (CALLBACK TaskbarAttributeWorker:: *proc)(DWORD, HWND, LONG, LONG, DWORD, DWORD));
	static wil::unique_hwineventhook CreateHook(DWORD eventMin, DWORD eventMax, WINEVENTPROC proc);
	void ReturnToStock();
	void InsertTaskbar(HMONITOR mon, Window window);
	static BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData);
	static HMONITOR GetTaskbarMonitor(Window taskbar);
	static TaskbarType GetTaskbarType(Window taskbar);

	inline static wil::unique_hwineventhook CreateHook(DWORD event, WINEVENTPROC proc)
	{
		return CreateHook(event, event, proc);
	}

public:
	TaskbarAttributeWorker(HINSTANCE hInstance, DynamicLoader &loader, const std::optional<std::filesystem::path> &storageFolder);

	void ResetState(bool manual = false);

	~TaskbarAttributeWorker() noexcept(false);
};
