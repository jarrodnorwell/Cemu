// Implements the interface Cemu's core uses to talk to its window (src/gui/interface/WindowSystem.h) without a GUI.

#include "CemuIOS.h"
#include "Common/precompiled.h"
#include "gui/interface/WindowSystem.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Renderer/Metal/MetalRenderer.h"
#include "Cafe/CafeSystem.h"

#include "BridgeCore.h"

static WindowSystem::WindowInfo s_windowInfo{};
static std::atomic_bool s_showsPadOnMain = false;

namespace bridge
{
	void SetSurface(bool padView, void* metalLayer)
	{
		auto& window = padView ? s_windowInfo.window_pad : s_windowInfo.window_main;
		window.backend = WindowSystem::WindowHandleInfo::Backend::Cocoa;
		window.surface = metalLayer;
		(padView ? s_windowInfo.canvas_pad : s_windowInfo.canvas_main) = window;
		if (padView)
			s_windowInfo.pad_open = metalLayer != nullptr;
	}

	void SetSurfaceSize(bool padView, int width, int height, double scale)
	{
		width = std::max(width, 1);
		height = std::max(height, 1);
		if (padView)
		{
			s_windowInfo.phys_pad_width = width;
			s_windowInfo.phys_pad_height = height;
			s_windowInfo.pad_width = (sint32)(width / scale);
			s_windowInfo.pad_height = (sint32)(height / scale);
			s_windowInfo.pad_dpi_scale = scale;
		}
		else
		{
			s_windowInfo.phys_width = width;
			s_windowInfo.phys_height = height;
			s_windowInfo.width = (sint32)(width / scale);
			s_windowInfo.height = (sint32)(height / scale);
			s_windowInfo.dpi_scale = scale;
		}
	}

	bool HasSurface(bool padView)
	{
		return (padView ? s_windowInfo.window_pad : s_windowInfo.window_main).surface != nullptr;
	}

	void SetPaused(bool paused)
	{
		s_windowInfo.app_active = !paused; // see CemuIOS::WaitWhileInBackground
	}

	void SetShowsPadOnMain(bool state)
	{
		s_showsPadOnMain = state;
	}
} // namespace bridge

namespace WindowSystem
{
	void ShowErrorDialog(std::string_view message, std::string_view title, std::optional<ErrorCategory> errorCategory)
	{
		cemuLog_log(LogType::Force, "Error: {} {}", title, message);
		if (const auto& callback = bridge::GetCallbacks().error)
			callback(std::string(title), std::string(message));
	}

	void Create() {}

	WindowInfo& GetWindowInfo()
	{
		return s_windowInfo;
	}

	void UpdateWindowTitles(bool isIdle, bool isLoading, double fps)
	{
		if (const auto& callback = bridge::GetCallbacks().fps; callback && !isIdle)
			callback(isLoading ? 0.0 : fps);
	}

	void GetWindowSize(int& w, int& h)
	{
		w = s_windowInfo.width;
		h = s_windowInfo.height;
	}

	void GetPadWindowSize(int& w, int& h)
	{
		w = s_windowInfo.pad_open ? s_windowInfo.pad_width.load() : 0;
		h = s_windowInfo.pad_open ? s_windowInfo.pad_height.load() : 0;
	}

	void GetWindowPhysSize(int& w, int& h)
	{
		w = s_windowInfo.phys_width;
		h = s_windowInfo.phys_height;
	}

	void GetPadWindowPhysSize(int& w, int& h)
	{
		w = s_windowInfo.pad_open ? s_windowInfo.phys_pad_width.load() : 0;
		h = s_windowInfo.pad_open ? s_windowInfo.phys_pad_height.load() : 0;
	}

	double GetWindowDPIScale()
	{
		return s_windowInfo.dpi_scale;
	}

	double GetPadDPIScale()
	{
		return s_windowInfo.pad_open ? s_windowInfo.pad_dpi_scale.load() : 1.0;
	}

	bool IsPadWindowOpen()
	{
		return s_windowInfo.pad_open;
	}

	bool IsKeyDown(uint32 key)
	{
		return s_windowInfo.get_keystate(key);
	}

	bool IsKeyDown(PlatformKeyCodes key)
	{
		// The core shows the GamePad screen in the main window for as long as the tab key is held
		return key == PlatformKeyCodes::TAB && s_showsPadOnMain;
	}

	std::string GetKeyCodeName(uint32 key)
	{
		return fmt::format("key_{}", key);
	}

	bool InputConfigWindowHasFocus()
	{
		return false;
	}

	void NotifyGameLoaded() {}
	void NotifyGameExited() {}
	void RefreshGameList() {}

	bool IsFullScreen()
	{
		return true;
	}

	void CaptureInput(const ControllerState& currentState, const ControllerState& lastState) {}
} // namespace WindowSystem
