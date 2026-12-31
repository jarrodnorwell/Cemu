#pragma once

// C++ side of the bridge. No Cemu headers and no Apple headers, so the Objective-C++ files never see both.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bridge
{
	enum class Result
	{
		Ok,
		Folders,
		AddressSpace,
		GPUNotSupported,
		InvalidGame,
		MissingKey,
		MountFailed,
		Internal,
	};

	struct Status
	{
		Result result = Result::Ok;
		std::string message;
		explicit operator bool() const { return result == Result::Ok; }
	};

	// all paths are UTF-8
	struct Paths
	{
		std::string executable;
		std::string root;		 // user data and config
		std::string cache;		 // shader caches
		std::string bundledData; // gameProfiles and resources
	};

	struct Game
	{
		uint64_t titleId = 0;
		std::string name;
		std::string path;
		uint32_t region = 0;
		uint32_t version = 0;
		bool hasUpdate = false;
		bool hasDLC = false;
	};

	// Called from arbitrary threads. Set once before InitCore.
	struct Callbacks
	{
		std::function<void(const std::string& title, const std::string& message)> error;
		std::function<void(double)> fps;
		std::function<void()> processExit; // the game ended by itself
	};

	// --- BridgeCore.cpp. Not thread safe, called from one serial queue.
	Status CreateFolders(const Paths& paths);
	void SetCallbacks(Callbacks callbacks);
	const Callbacks& GetCallbacks();
	Status InitCore(); // no-op when already done
	std::vector<Game> LoadGames(const std::vector<std::string>& gameFolders);
	std::vector<uint8_t> LoadIconTGA(uint64_t titleId);
	Status PrepareTitle(uint64_t titleId);
	Status PrepareFile(const std::string& path);
	void SetUseRecompiler(bool state); // before PrepareTitle or PrepareFile, which start the recompiler
	Status Launch();
	void Stop();
	void SetVolume(int volume);

	// --- CemuEmulator.mm. Only inside a catch block. Handles Objective-C exceptions, which the C++ files cannot name.
	std::string DescribeCurrentException(std::string& callStack);

	// --- BridgeWindow.cpp. Sizes in pixels.
	void SetSurface(bool padView, void* metalLayer);
	void SetSurfaceSize(bool padView, int width, int height, double scale);
	bool HasSurface(bool padView);
	void SetPaused(bool paused);
	void SetShowsPadOnMain(bool state);

	// --- BridgeInput.cpp
	enum class Button : uint32_t
	{
		A, B, X, Y, L, R, ZL, ZR, Plus, Minus, Home, Up, Down, Left, Right, StickL, StickR,
		Count
	};
	enum class ControllerType
	{
		None,
		GamePad,
		Pro,
	};
	constexpr int kMaxPlayers = 8;

	void InitInput(); // connects the controllers that were set before the core was initialized
	bool SetControllerType(int player, ControllerType type);
	ControllerType GetControllerType(int player);
	void SetButton(int player, Button button, bool pressed);
	void SetStick(int player, bool right, float x, float y);
	void SetTouch(int player, bool down, float x, float y);
	void ResetInput(int player);
} // namespace bridge
