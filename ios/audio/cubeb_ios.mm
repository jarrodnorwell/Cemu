// The part of the cubeb API that Cemu uses, implemented on RemoteIO.
//
// cubeb's own AudioUnit backend no longer compiles for iOS (it uses macOS-only AudioObject calls outside of its
// TARGET_OS_IPHONE guards), so only the public cubeb headers are used and this file provides the functions.
// Output only: opening an input stream reports CUBEB_ERROR_NOT_SUPPORTED.

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>

#include <cubeb/cubeb.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

struct cubeb
{
	int unused;
};

struct cubeb_stream
{
	AudioUnit unit = nullptr;
	cubeb_data_callback dataCallback = nullptr;
	cubeb_state_callback stateCallback = nullptr;
	void* userPtr = nullptr;
	uint32_t channels = 2; // as delivered by the client. The unit always plays mono or stereo
	uint32_t outputChannels = 2;
	std::atomic<float> volume{1.0f};
	std::atomic<uint64_t> position{0};
	std::vector<int16_t> mixBuffer;
	bool started = false; // guarded by s_streamsMutex
};

static constexpr UInt32 kMaxFramesPerSlice = 4096;

static std::mutex s_streamsMutex;
static std::vector<cubeb_stream*> s_streams;

static int16_t Saturate(float v)
{
	return (int16_t)std::clamp(v, -32768.0f, 32767.0f);
}

// channel order is L R C LFE BL BR (SL SR), or L R BL BR for four channels
static void DownmixFrame(const int16_t* in, uint32_t channels, int16_t* out)
{
	constexpr float k = 0.7071f;
	float l = in[0], r = in[1];
	if (channels == 4)
	{
		l += in[2] * k;
		r += in[3] * k;
	}
	else
	{
		if (channels >= 3)
		{
			l += in[2] * k;
			r += in[2] * k;
		}
		if (channels >= 6)
		{
			l += in[4] * k;
			r += in[5] * k;
		}
		if (channels >= 8)
		{
			l += in[6] * k;
			r += in[7] * k;
		}
	}
	out[0] = Saturate(l);
	out[1] = Saturate(r);
}

static OSStatus RenderCallback(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* timeStamp, UInt32 bus, UInt32 frames, AudioBufferList* buffers)
{
	auto* stream = (cubeb_stream*)user;
	auto* out = (int16_t*)buffers->mBuffers[0].mData;
	const size_t outSamples = (size_t)frames * stream->outputChannels;
	if (frames > kMaxFramesPerSlice)
	{
		memset(out, 0, outSamples * sizeof(int16_t));
		return noErr;
	}
	const bool direct = stream->channels == stream->outputChannels;
	int16_t* target = direct ? out : stream->mixBuffer.data();
	const long written = std::max(stream->dataCallback(stream, stream->userPtr, nullptr, target, frames), 0l);
	if ((UInt32)written < frames)
		memset(target + (size_t)written * stream->channels, 0, (size_t)(frames - written) * stream->channels * sizeof(int16_t));
	if (!direct)
	{
		for (UInt32 i = 0; i < frames; i++)
			DownmixFrame(target + (size_t)i * stream->channels, stream->channels, out + (size_t)i * 2);
	}
	const float volume = stream->volume.load(std::memory_order_relaxed);
	if (volume != 1.0f)
	{
		for (size_t i = 0; i < outSamples; i++)
			out[i] = Saturate(out[i] * volume);
	}
	stream->position.fetch_add(frames, std::memory_order_relaxed);
	return noErr;
}

// Calls, alarms and route losses stop the units without telling Cemu. Start them again once the session is back.
static void InstallSessionObservers()
{
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		void (^restart)(NSNotification*) = ^(NSNotification* note) {
			NSNumber* type = note.userInfo[AVAudioSessionInterruptionTypeKey];
			if (type != nil && type.unsignedIntegerValue == AVAudioSessionInterruptionTypeBegan)
				return;
			[[AVAudioSession sharedInstance] setActive:YES error:nil];
			std::unique_lock lock(s_streamsMutex);
			for (cubeb_stream* stream : s_streams)
			{
				if (stream->started)
					AudioOutputUnitStart(stream->unit);
			}
		};
		NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
		NSOperationQueue* queue = [[NSOperationQueue alloc] init];
		[center addObserverForName:AVAudioSessionInterruptionNotification object:nil queue:queue usingBlock:restart];
		[center addObserverForName:AVAudioSessionMediaServicesWereResetNotification object:nil queue:queue usingBlock:restart];
	});
}

int cubeb_init(cubeb** context, char const* context_name, char const* backend_name)
{
	*context = new cubeb{};
	InstallSessionObservers();
	return CUBEB_OK;
}

void cubeb_destroy(cubeb* context)
{
	delete context;
}

char const* cubeb_get_backend_id(cubeb* context)
{
	return "remoteio";
}

int cubeb_get_min_latency(cubeb* context, cubeb_stream_params* params, uint32_t* latency_frames)
{
	*latency_frames = 256; // the session's IO buffer duration decides
	return CUBEB_OK;
}

int cubeb_enumerate_devices(cubeb* context, cubeb_device_type devtype, cubeb_device_collection* collection)
{
	return CUBEB_ERROR_NOT_SUPPORTED; // iOS routes audio itself, Cemu falls back to its "default" device
}

int cubeb_device_collection_destroy(cubeb* context, cubeb_device_collection* collection)
{
	return CUBEB_OK;
}

int cubeb_stream_init(cubeb* context, cubeb_stream** streamOut, char const* stream_name, cubeb_devid input_device, cubeb_stream_params* input_params,
	cubeb_devid output_device, cubeb_stream_params* output_params, uint32_t latency_frames, cubeb_data_callback data_callback,
	cubeb_state_callback state_callback, void* user_ptr)
{
	*streamOut = nullptr;
	if (input_params || !output_params || output_params->format != CUBEB_SAMPLE_S16LE)
		return CUBEB_ERROR_NOT_SUPPORTED;

	auto* stream = new cubeb_stream();
	stream->dataCallback = data_callback;
	stream->stateCallback = state_callback;
	stream->userPtr = user_ptr;
	stream->channels = output_params->channels;
	stream->outputChannels = std::min(output_params->channels, 2u);
	if (stream->channels > 2)
		stream->mixBuffer.resize((size_t)kMaxFramesPerSlice * stream->channels);

	AudioComponentDescription description{};
	description.componentType = kAudioUnitType_Output;
	description.componentSubType = kAudioUnitSubType_RemoteIO;
	description.componentManufacturer = kAudioUnitManufacturer_Apple;
	AudioComponent component = AudioComponentFindNext(nullptr, &description);
	if (!component || AudioComponentInstanceNew(component, &stream->unit) != noErr)
	{
		delete stream;
		return CUBEB_ERROR;
	}

	AudioStreamBasicDescription format{};
	format.mSampleRate = output_params->rate;
	format.mFormatID = kAudioFormatLinearPCM;
	format.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
	format.mBitsPerChannel = 16;
	format.mChannelsPerFrame = stream->outputChannels;
	format.mFramesPerPacket = 1;
	format.mBytesPerFrame = stream->outputChannels * sizeof(int16_t);
	format.mBytesPerPacket = format.mBytesPerFrame;
	AURenderCallbackStruct callback{RenderCallback, stream};
	UInt32 maxFrames = kMaxFramesPerSlice;

	if (AudioUnitSetProperty(stream->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format)) != noErr ||
		AudioUnitSetProperty(stream->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof(callback)) != noErr ||
		AudioUnitSetProperty(stream->unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames, sizeof(maxFrames)) != noErr ||
		AudioUnitInitialize(stream->unit) != noErr)
	{
		AudioComponentInstanceDispose(stream->unit);
		delete stream;
		return CUBEB_ERROR;
	}
	std::unique_lock lock(s_streamsMutex);
	s_streams.push_back(stream);
	*streamOut = stream;
	return CUBEB_OK;
}

int cubeb_stream_start(cubeb_stream* stream)
{
	std::unique_lock lock(s_streamsMutex);
	if (AudioOutputUnitStart(stream->unit) != noErr)
		return CUBEB_ERROR;
	stream->started = true;
	return CUBEB_OK;
}

int cubeb_stream_stop(cubeb_stream* stream)
{
	std::unique_lock lock(s_streamsMutex);
	stream->started = false;
	return AudioOutputUnitStop(stream->unit) == noErr ? CUBEB_OK : CUBEB_ERROR;
}

void cubeb_stream_destroy(cubeb_stream* stream)
{
	{
		std::unique_lock lock(s_streamsMutex);
		std::erase(s_streams, stream);
		stream->started = false;
		AudioOutputUnitStop(stream->unit);
	}
	AudioUnitUninitialize(stream->unit);
	AudioComponentInstanceDispose(stream->unit);
	delete stream;
}

int cubeb_stream_get_position(cubeb_stream* stream, uint64_t* position)
{
	*position = stream->position.load(std::memory_order_relaxed);
	return CUBEB_OK;
}

int cubeb_stream_set_volume(cubeb_stream* stream, float volume)
{
	stream->volume.store(volume, std::memory_order_relaxed);
	return CUBEB_OK;
}
