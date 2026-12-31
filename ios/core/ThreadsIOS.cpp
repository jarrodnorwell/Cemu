#include "util/helpers/helpers.h"
#include "Cemu/Logging/CemuLogging.h"

#include <Foundation/Foundation.hpp>
#include <pthread/qos.h>

namespace CemuIOS
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		thread_local bool t_isShaderCompiler = false;
		thread_local qos_class_t t_qos = QOS_CLASS_UNSPECIFIED;

		std::atomic<Clock::rep> s_shaderLoadStart{0};
		std::atomic_uint32_t s_loadedShaders{0};
		Clock::time_point s_pipelineLoadStart;

		void SetQoS(qos_class_t qos)
		{
			if (t_qos == qos)
				return;
			pthread_set_qos_class_self_np(qos, 0);
			t_qos = qos;
		}

		sint64 MillisecondsSince(Clock::time_point start)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
		}
	}

	void ThreadNamed(const char* name)
	{
		const std::string_view n(name);
		// emulated CPU cores and the GPU thread. Also the pipeline loader, nothing else needs the CPU on the loading screen
		if (n.starts_with("OSSched") || n == "LatteThread" || n == "plCacheCompiler")
			SetQoS(QOS_CLASS_USER_INITIATED);
		// pipelines compiled during gameplay must not take time from the emulation
		else if (n == "compilePl")
			SetQoS(QOS_CLASS_DEFAULT);
		else if (n == "mtlShaderComp")
			t_isShaderCompiler = true; // depends on the shader, see CompileScope
	}

	uint32_t ShaderCompilerThreadCount()
	{
		return std::clamp<uint32>(GetPhysicalCoreCount(), 2, 6);
	}

	CompileScope::CompileScope() : m_pool(NS::AutoreleasePool::alloc()->init())
	{
	}

	CompileScope::CompileScope(bool isLoadingScreen) : CompileScope()
	{
		if (isLoadingScreen)
		{
			Clock::rep expected = 0;
			s_shaderLoadStart.compare_exchange_strong(expected, Clock::now().time_since_epoch().count());
			s_loadedShaders++;
		}
		if (t_isShaderCompiler)
			SetQoS(isLoadingScreen ? QOS_CLASS_USER_INITIATED : QOS_CLASS_DEFAULT);
	}

	CompileScope::~CompileScope()
	{
		static_cast<NS::AutoreleasePool*>(m_pool)->release();
	}

	void PipelineLoadingBegin()
	{
		// cached shaders are always loaded right before the pipelines
		const Clock::rep start = s_shaderLoadStart.exchange(0);
		const uint32 count = s_loadedShaders.exchange(0);
		cemuLog_log(LogType::Force, "Shader cache: {} shaders loaded in {}ms", count, start ? MillisecondsSince(Clock::time_point(Clock::duration(start))) : 0);
		s_pipelineLoadStart = Clock::now();
	}

	void PipelineLoadingEnd(uint32_t pipelineCount)
	{
		cemuLog_log(LogType::Force, "Pipeline cache: {} pipelines loaded in {}ms", pipelineCount, MillisecondsSince(s_pipelineLoadStart));
	}
}
