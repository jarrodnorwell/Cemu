// Start-up, title list and booting. This is what CemuApp::OnInit, main.cpp and MainWindow::FileLoad do on the desktop.

#include "CemuIOS.h"
#include "Common/precompiled.h"
#include "gui/interface/WindowSystem.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Metal/MetalRenderer.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/TitleList/GameInfo.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "audio/IAudioAPI.h"
#include "audio/IAudioInputAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/LaunchSettings.h"
#include "config/NetworkSettings.h"
#include "input/InputManager.h"
#include "util/crypto/aes128.h"
#include "util/helpers/helpers.h"

#include <boost/algorithm/string.hpp>
#include <sys/mman.h>

#include "BridgeCore.h"
#include "CachedInterpreter.h"

// normally in main.cpp
std::atomic_bool g_isGPUInitFinished = false;
void requireConsole() {}

namespace
{
	using bridge::Result;
	using bridge::Status;

	bridge::Callbacks s_callbacks;
	bool s_pathsSet = false;
	bool s_coreInitialized = false;

	class SystemImplementation : public CafeSystem::SystemImplementation
	{
		void CafeRecreateCanvas() override {} // only requested by the Vulkan renderer
		void CafePPCProcessExit() override
		{
			if (s_callbacks.processExit)
				s_callbacks.processExit();
		}
		void CafeUSBInputChanged() override {}
	} s_systemImplementation;

	// Runs fn and turns exceptions into a status, nothing may be thrown into Objective-C
	template<typename TFunc>
	Status Guarded(TFunc&& fn)
	{
		try
		{
			return fn();
		}
		catch (const std::exception& ex)
		{
			cemuLog_log(LogType::Force, "iOS bridge: {}", ex.what());
			return {Result::Internal, ex.what()};
		}
		catch (...)
		{
			std::string callStack;
			const std::string description = bridge::DescribeCurrentException(callStack);
			cemuLog_log(LogType::Force, "iOS bridge: {}\n{}", description, callStack);
			cemuLog_waitForFlush();
			return {Result::Internal, description};
		}
	}

	// Port of CemuApp::CreateDefaultMLCFiles
	void CreateMLC(const fs::path& mlc)
	{
		const fs::path directories[] = {
			mlc / "sys",
			mlc / "usr/title/00050000", // base
			mlc / "usr/title/0005000c", // dlc
			mlc / "usr/title/0005000e", // update
			mlc / "usr/save/00050010/1004a000/user/common/db", // Mii Maker saves
			mlc / "usr/save/00050010/1004a100/user/common/db",
			mlc / "usr/save/00050010/1004a200/user/common/db",
			mlc / "sys/title/0005001b/1005c000/content", // language files
		};
		for (const auto& path : directories)
			fs::create_directories(path);

		const fs::path langDir = mlc / "sys/title/0005001b/1005c000/content";
		if (const fs::path file = langDir / "language.txt"; !fs::exists(file))
		{
			std::ofstream stream(file);
			for (const char* lang : {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"})
				stream << '"' << lang << "\",\n";
		}
		if (const fs::path file = langDir / "country.txt"; !fs::exists(file))
		{
			std::ofstream stream(file);
			for (sint32 i = 0; i < NCrypto::GetCountryCount(); i++)
			{
				const char* country = NCrypto::GetCountryAsString(i);
				if (boost::iequals(country, "NN"))
					stream << "NULL,\n";
				else
					stream << '"' << country << "\",\n";
			}
		}
	}

	// The emulated 4 GB address space and the recompiler's jump table are reserved in one piece each. Cemu exits the process if
	// that fails, so find out before.
	bool CanReserveAddressSpace()
	{
		constexpr size_t size = 6ull << 30;
		void* p = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
		if (p == MAP_FAILED)
			return false;
		munmap(p, size);
		return true;
	}
} // namespace

namespace bridge
{
	void SetCallbacks(Callbacks callbacks)
	{
		s_callbacks = std::move(callbacks);
	}

	const Callbacks& GetCallbacks()
	{
		return s_callbacks;
	}

	Status CreateFolders(const Paths& paths)
	{
		return Guarded([&]() -> Status {
			if (s_coreInitialized)
				return {Result::Internal, "The folders cannot be changed after the core was started"};
			const fs::path root = _utf8ToPath(paths.root);
			try
			{
				const fs::path cache = _utf8ToPath(paths.cache);
				for (const auto& path : {root, cache, root / "games", root / "graphicPacks", root / "gameProfiles", root / "controllerProfiles", root / "memorySearcher"})
					fs::create_directories(path);

				std::set<fs::path> notWritable;
				ActiveSettings::SetPaths(false, _utf8ToPath(paths.executable), root, root, cache, _utf8ToPath(paths.bundledData), notWritable);
				if (!notWritable.empty())
					return {Result::Folders, fmt::format("{} is not writable", _pathToUtf8(*notWritable.begin()))};
				CreateMLC(root / "mlc01");
			}
			catch (const fs::filesystem_error& ex)
			{
				return {Result::Folders, ex.what()};
			}

			if (const fs::path keys = root / "keys.txt"; !fs::exists(keys))
			{
				std::ofstream stream(keys);
				stream << "# this file contains keys needed for decryption of disc file system data (WUD/WUX)\n"
						  "# 1 key per line, any text after a '#' character is considered a comment\n"
						  "# the emulator will automatically pick the right key\n";
			}

			GetConfigHandle().SetFilename((root / "settings.xml").generic_wstring());
			std::error_code ec;
			if (fs::exists(root / "settings.xml", ec))
				GetConfigHandle().Load();
			s_pathsSet = true;
			return {};
		});
	}

	Status InitCore()
	{
		if (s_coreInitialized)
			return {};
		if (!s_pathsSet)
			return {Result::Folders, "The folders have not been initialized"};
		if (!CanReserveAddressSpace())
			return {Result::AddressSpace, "iOS did not allow the app to reserve the memory of the emulated console. Add the "
										  "com.apple.developer.kernel.extended-virtual-addressing entitlement to the app."};
		return Guarded([]() -> Status {
			auto& config = GetConfig();
			config.graphic_api = kMetal;
			config.mlc_path = std::string(); // always <root>/mlc01, the absolute path of an app's container is not stable
			config.game_paths.clear();
			config.audio_api = IAudioAPI::Cubeb;
			NetworkConfig::LoadOnce();
			GetConfigHandle().Save();

			ActiveSettings::Init();
			LatteOverlay_init();
			AES128_init();
			PPCTimer_init();
			// ExceptionHandler_Init() is skipped on purpose, crash reporting belongs to the host app

			auto audio = std::async(std::launch::async, [] {
				IAudioAPI::InitializeStatic();
				IAudioInputAPI::InitializeStatic();
			});
			auto graphicPacks = std::async(std::launch::async, [] { GraphicPack2::LoadAll(); });
			InputManager::instance().load();
			audio.get();
			graphicPacks.get();

			CafeSystem::SetImplementation(&s_systemImplementation);
			CafeSystem::Initialize();
			InitInput();

			const fs::path mlc = ActiveSettings::GetMlcPath();
			CafeTitleList::Initialize(ActiveSettings::GetUserDataPath("title_list_cache.xml"));
			CafeTitleList::SetMLCPath(mlc);
			CafeSaveList::Initialize();
			CafeSaveList::SetMLCPath(mlc);
			CafeSaveList::Refresh();
			s_coreInitialized = true;
			return {};
		});
	}

	std::vector<Game> LoadGames(const std::vector<std::string>& gameFolders)
	{
		std::vector<Game> games;
		Guarded([&]() -> Status {
			CafeTitleList::ClearScanPaths();
			for (const auto& folder : gameFolders)
				CafeTitleList::AddScanPath(_utf8ToPath(folder));
			CafeTitleList::Refresh();
			while (CafeTitleList::IsScanning())
				std::this_thread::sleep_for(std::chrono::milliseconds(10));

			std::set<TitleId> visited;
			for (TitleId titleId : CafeTitleList::GetAllTitleIds())
			{
				TitleId baseTitleId;
				if (!CafeTitleList::FindBaseTitleId(titleId, baseTitleId) || !visited.insert(baseTitleId).second)
					continue;
				GameInfo2 info = CafeTitleList::GetGameInfo(baseTitleId);
				// updates and DLC without the game, and console firmware
				if (!info.IsValid() || info.IsSystemDataTitle())
					continue;
				Game game;
				game.titleId = baseTitleId;
				game.name = info.GetTitleName();
				std::replace(game.name.begin(), game.name.end(), '\n', ' ');
				game.path = _pathToUtf8(info.GetBase().GetPath());
				if (const auto region = info.GetRegion(); region != CafeConsoleRegion::Auto)
					game.region = (uint32)region;
				game.version = info.GetVersion();
				game.hasUpdate = info.HasUpdate();
				game.hasDLC = info.HasAOC();
				games.push_back(std::move(game));
			}
			std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) { return boost::ilexicographical_compare(a.name, b.name); });
			return {};
		});
		return games;
	}

	std::vector<uint8_t> LoadIconTGA(uint64_t titleId)
	{
		std::vector<uint8_t> icon;
		Guarded([&]() -> Status {
			TitleInfo titleInfo;
			if (!CafeTitleList::GetFirstByTitleId(titleId, titleInfo))
				return {};
			const std::string mountPath = TitleInfo::GetUniqueTempMountingPath();
			if (!titleInfo.Mount(mountPath, "", FSC_PRIORITY_BASE))
				return {};
			auto data = fsc_extractFile((mountPath + "/meta/iconTex.tga").c_str());
			if (!data)
			{
				// homebrew bundles may compress it
				if (auto compressed = fsc_extractFile((mountPath + "/meta/iconTex.tga.gz").c_str()))
					data = zlibDecompress(*compressed, 70 * 1024);
			}
			titleInfo.Unmount(mountPath);
			if (data)
				icon = std::move(*data);
			return {};
		});
		return icon;
	}

	Status PrepareTitle(uint64_t titleId)
	{
		return Guarded([&]() -> Status {
			TitleId baseTitleId;
			if (!CafeTitleList::FindBaseTitleId(titleId, baseTitleId) || !CafeTitleList::GetGameInfo(baseTitleId).IsValid())
				return {Result::InvalidGame, "The base files of the game were not found"};
			switch (CafeSystem::PrepareForegroundTitle(baseTitleId))
			{
			case CafeSystem::PREPARE_STATUS_CODE::SUCCESS:
				return {};
			case CafeSystem::PREPARE_STATUS_CODE::UNABLE_TO_MOUNT:
				return {Result::MountFailed, "The files of the game could not be opened"};
			default:
				return {Result::InvalidGame, "The executable of the game is damaged"};
			}
		});
	}

	Status PrepareFile(const std::string& utf8Path)
	{
		return Guarded([&]() -> Status {
			const fs::path path = _utf8ToPath(utf8Path);
			TitleInfo title{path};
			if (title.IsValid())
			{
				// not necessarily in one of the scanned folders
				CafeTitleList::AddTitleFromPath(path);
				return PrepareTitle(title.GetAppTitleId());
			}
			const CafeTitleFileType type = DetermineCafeSystemFileType(path);
			if (type == CafeTitleFileType::RPX || type == CafeTitleFileType::ELF)
			{
				if (CafeSystem::PrepareForegroundTitleFromStandaloneRPX(path) == CafeSystem::PREPARE_STATUS_CODE::SUCCESS)
					return {};
				return {Result::InvalidGame, "The executable could not be loaded"};
			}
			if (title.GetInvalidReason() == TitleInfo::InvalidReason::NO_DISC_KEY)
				return {Result::MissingKey, "The disc image is encrypted and keys.txt does not contain its key"};
			if (title.GetFormat() == TitleInfo::TitleDataFormat::NUS && title.GetInvalidReason() == TitleInfo::InvalidReason::NO_TITLE_TIK)
				return {Result::MissingKey, "The title is encrypted and title.tik is missing"};
			return {Result::InvalidGame, "The file is not a Wii U game"};
		});
	}

	void SetUseRecompiler(bool state)
	{
		// the option of the desktop version, there is no other way to set it
		LaunchSettings::HandleCommandline(std::vector<std::wstring>{state ? L"--force-multicore-interpreter=false" : L"--force-multicore-interpreter=true"});
	}

	Status Launch()
	{
		return Guarded([&]() -> Status {
			g_renderer = std::make_unique<MetalRenderer>();
			auto* renderer = static_cast<MetalRenderer*>(g_renderer.get());
			int width, height;
			WindowSystem::GetWindowPhysSize(width, height);
			renderer->InitializeLayer({width, height}, true);
			if (HasSurface(true))
			{
				WindowSystem::GetPadWindowPhysSize(width, height);
				renderer->InitializeLayer({width, height}, false);
			}
			// same condition as in PPCRecompiler_init()
			CachedInterpreter_Shutdown();
			if (ActiveSettings::GetCPUMode() == CPUMode::SinglecoreInterpreter || LaunchSettings::ForceInterpreter() || LaunchSettings::ForceMultiCoreInterpreter())
				CachedInterpreter_Init();
			CafeSystem::LaunchForegroundTitle();
			return {};
		});
	}

	void Stop()
	{
		Guarded([]() -> Status {
			CafeSystem::ShutdownTitle();
			CachedInterpreter_Shutdown();
			// The layers belong to the views. This detaches them before the renderer is destroyed.
			if (g_renderer)
			{
				auto* renderer = static_cast<MetalRenderer*>(g_renderer.get());
				renderer->ShutdownLayer(true);
				renderer->ShutdownLayer(false);
			}
			return {};
		});
	}

	void SetVolume(int volume)
	{
		volume = std::clamp(volume, 0, 100);
		GetConfig().tv_volume = volume;
		std::shared_lock lock(g_audioMutex);
		if (g_tvAudio)
			g_tvAudio->SetVolume(volume);
	}
} // namespace bridge
