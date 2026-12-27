#include "tapsite.hpp"
#include <format>

#include "constants.hpp"
#include "util/string_macros.hpp"
#include "win32.hpp"

using PFN_INITIALIZE_XAML_DIAGNOSTICS_EX = decltype(&InitializeXamlDiagnosticsEx);

winrt::weak_ref<VisualTreeWatcher> TAPSite::s_VisualTreeWatcher;

wil::unique_event_nothrow TAPSite::GetReadyEvent(DWORD pid)
{
	wil::unique_event_nothrow readyEvent;
	// Scope the ready event per Explorer PID so a dying Explorer instance cannot
	// leave a stale signaled event that wakes up injection for the newly spawned one.
	const auto eventName = std::format(L"{}_{}", TAP_READY_EVENT.c_str(), pid);
	winrt::check_hresult(readyEvent.create(wil::EventOptions::ManualReset, eventName.c_str()));
	return readyEvent;
}

DWORD TAPSite::Install(void*)
{
	const DWORD pid = GetCurrentProcessId();
	const auto event = GetReadyEvent(pid);

	auto [location, hr] = win32::GetDllLocation(wil::GetModuleInstanceHandle());
	if (FAILED(hr)) [[unlikely]]
	{
		event.SetEvent();
		return hr;
	}

	const wil::unique_hmodule wux(LoadLibraryEx(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
	if (!wux) [[unlikely]]
	{
		event.SetEvent();
		return HRESULT_FROM_WIN32(GetLastError());
	}

	const auto ixde = reinterpret_cast<PFN_INITIALIZE_XAML_DIAGNOSTICS_EX>(GetProcAddress(wux.get(), UTIL_STRINGIFY_UTF8(InitializeXamlDiagnosticsEx)));
	if (!ixde) [[unlikely]]
	{
		event.SetEvent();
		return HRESULT_FROM_WIN32(GetLastError());
	}

	// Retry from VisualDiagConnection1 on every round so that when Explorer's XAML
	// diagnostics endpoint is not ready yet on the first attempt (common right after
	// restarting Explorer), we connect as soon as slot 1 comes up instead of spending
	// 30 seconds probing unused higher connection numbers. Also probe slots 1..5 per
	// round in case lower slots are occupied by another diagnostics client.
	static constexpr uint8_t MAX_ROUNDS = 120; // 120 * 250ms = 30s
	static constexpr uint8_t MAX_SLOTS = 5;
	for (uint8_t round = 0; round < MAX_ROUNDS; ++round)
	{
		for (uint8_t slot = 1; slot <= MAX_SLOTS; ++slot)
		{
			// We need this to exist because XAML Diagnostics can only be initialized once per thread
			// future calls simply return S_OK without doing anything.
			std::thread([&hr, ixde, pid, &location, conn = std::format(L"VisualDiagConnection{}", static_cast<int>(slot))]
			{
				hr = ixde(conn.c_str(), pid, nullptr, location.c_str(), CLSID_TAPSite, nullptr);
			}).join();

			if (SUCCEEDED(hr))
			{
				return S_OK;
			}
		}

		Sleep(250);
	}

	event.SetEvent();
	return hr;
}

HRESULT TAPSite::SetSite(IUnknown *pUnkSite) try
{
	// only ever 1 VTW at once
	if (s_VisualTreeWatcher.get())
	{
		throw winrt::hresult_illegal_method_call();
	}

	site.copy_from(pUnkSite);

	if (site)
	{
		s_VisualTreeWatcher = winrt::make_self<VisualTreeWatcher>(site, GetReadyEvent(GetCurrentProcessId()));
	}

	return S_OK;
}
catch (...)
{
	return winrt::to_hresult();
}

HRESULT TAPSite::GetSite(REFIID riid, void **ppvSite) noexcept
{
	return site.as(riid, ppvSite);
}
