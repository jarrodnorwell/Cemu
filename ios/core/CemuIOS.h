// Everything Cemu's own sources need to know about iOS.
//
// This header is compiled in front of Cemu's precompiled header (see ios/CMakeLists.txt), so no file in src/ has to include it.
// src/ only contains short calls into the CemuIOS namespace, each inside #ifdef CEMU_PLATFORM_IOS. The code behind them is in this folder.
#pragma once

#include <boost/predef/os.h>
#include <cstdint>

#include "NoMapJIT.h"

#if !BOOST_OS_IOS
#error "This header is only for iOS builds"
#endif

#define CEMU_PLATFORM_IOS 1

// iOS shares nearly all of its platform layer with macOS (mach, sysctl, libkern, ...), so it uses Cemu's BOOST_OS_MACOS code
#undef BOOST_OS_MACOS
#define BOOST_OS_MACOS BOOST_VERSION_NUMBER_AVAILABLE
// predef only detects this if _XOPEN_SOURCE is defined
#undef BOOST_OS_UNIX
#define BOOST_OS_UNIX BOOST_VERSION_NUMBER_AVAILABLE

// Two things LatteShader.cpp and LatteBufferData.cpp otherwise only get from the Vulkan renderer's headers
#include "util/containers/robin_hood.h"
namespace VulkanRendererConst
{
	// values of LatteConst::ShaderType, checked in MetalIOS.cpp
	inline constexpr int SHADER_STAGE_INDEX_VERTEX = 0;
	inline constexpr int SHADER_STAGE_INDEX_FRAGMENT = 1;
	inline constexpr int SHADER_STAGE_INDEX_GEOMETRY = 2;
}

struct PPCInterpreter_t;
class LatteTexture;

namespace CemuIOS
{
	// --- CPU (CachedInterpreter.cpp)

	// runs PPC code in the cached interpreter until the cycles of the thread are used up. Does nothing if it is not active
	void RunTimeslice(PPCInterpreter_t* hCPU);
	// has to be called after PPC code was modified
	void CodeChanged(uint32_t startAddr, uint32_t endAddr);

	// --- Threads and shader compilation (ThreadsIOS.cpp)

	// gives the calling thread the priority that fits its job
	void ThreadNamed(const char* name);

	inline constexpr int SHADER_COMPILE_QUEUE_SIZE = 128; // instead of 32
	inline constexpr size_t PIPELINE_COMPILE_QUEUE_SIZE = 256; // instead of 50
	uint32_t ShaderCompilerThreadCount(); // instead of 2

	// put this on the stack while creating Metal objects on a compiler thread. Frees temporary Objective-C objects at the end
	class CompileScope
	{
	  public:
		CompileScope();
		explicit CompileScope(bool isLoadingScreen); // for shaders. Also picks the priority of the shader compiler threads
		~CompileScope();
		CompileScope(const CompileScope&) = delete;
		CompileScope& operator=(const CompileScope&) = delete;

	  private:
		void* m_pool;
	};

	// write the load times to log.txt
	void PipelineLoadingBegin();
	void PipelineLoadingEnd(uint32_t pipelineCount);

	// --- Metal (MetalIOS.cpp)

	// replaces BC compressed texture formats on GPUs that don't support them
	void AddTextureFormatFallbacks();
	bool CanCopyTexture(const LatteTexture* src, const LatteTexture* dst);
	// iOS rejects GPU work of apps in the background
	void WaitWhileInBackground();
	// recalculates where the picture goes, for the size of the drawable that is really used
	void UpdateScreenArea(int32_t& x, int32_t& y, int32_t& width, int32_t& height, bool padView, bool& clearBackground);
}
