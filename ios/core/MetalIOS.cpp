#include "gui/interface/WindowSystem.h"
#include "Cafe/HW/Latte/Core/LatteConst.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "Cafe/HW/Latte/Core/LatteTextureLoader.h"
#include "Cafe/HW/Latte/Renderer/Metal/LatteToMtl.h"

static_assert(VulkanRendererConst::SHADER_STAGE_INDEX_VERTEX == static_cast<int>(LatteConst::ShaderType::Vertex));
static_assert(VulkanRendererConst::SHADER_STAGE_INDEX_FRAGMENT == static_cast<int>(LatteConst::ShaderType::Pixel));
static_assert(VulkanRendererConst::SHADER_STAGE_INDEX_GEOMETRY == static_cast<int>(LatteConst::ShaderType::Geometry));

extern std::map<Latte::E_GX2SURFFMT, MetalPixelFormatInfo> MTL_COLOR_FORMAT_TABLE; // LatteToMtl.cpp

// CPU decoders for GPUs without support for BC compressed textures
// decodes to 8 bit per channel with TChannelCount output channels
template<sint32 TBlockSize, sint32 TDecodedChannels, sint32 TOutputChannels, bool TIsSigned, void (*TDecodeBlock)(uint8*, float*), typename TBlockedDecoder>
class TextureDecoder_BC_To_8Bit : public TextureDecoder, public SingletonClass<TextureDecoder_BC_To_8Bit<TBlockSize, TDecodedChannels, TOutputChannels, TIsSigned, TDecodeBlock, TBlockedDecoder>>
{
public:
	sint32 getBytesPerTexel(LatteTextureLoaderCtx* textureLoader) override
	{
		return TOutputChannels;
	}

	void decode(LatteTextureLoaderCtx* textureLoader, uint8* outputData) override
	{
		for (sint32 y = 0; y < textureLoader->height; y += textureLoader->stepY)
		{
			for (sint32 x = 0; x < textureLoader->width; x += textureLoader->stepX)
			{
				uint8* blockData = LatteTextureLoader_GetInput(textureLoader, x, y);
				const sint32 blockSizeX = std::min(4, textureLoader->width - x);
				const sint32 blockSizeY = std::min(4, textureLoader->height - y);
				float block[4 * 4 * TDecodedChannels];
				TDecodeBlock(blockData, block);
				for (sint32 py = 0; py < blockSizeY; py++)
				{
					uint8* output = outputData + (x + (y + py) * textureLoader->width) * TOutputChannels;
					for (sint32 px = 0; px < blockSizeX; px++)
					{
						const float* texel = block + (px + py * 4) * TDecodedChannels;
						for (sint32 c = 0; c < TOutputChannels; c++)
						{
							if constexpr (TIsSigned)
								*output++ = (uint8)(sint8)std::lround(std::clamp(texel[c], -1.0f, 1.0f) * 127.0f);
							else
								*output++ = (uint8)std::lround(std::clamp(texel[c], 0.0f, 1.0f) * 255.0f);
						}
					}
				}
			}
		}
	}

	void decodePixelToRGBA(uint8* blockData, uint8* outputPixel, uint8 blockOffsetX, uint8 blockOffsetY) override
	{
		TBlockedDecoder::getInstance()->decodePixelToRGBA(blockData, outputPixel, blockOffsetX, blockOffsetY);
	}
};

static void _decodeBC4Block_SNORM(uint8* blockData, float* rOutput)
{
	// a BC5 block consists of two BC4 blocks
	uint8 bc5Block[16];
	memcpy(bc5Block, blockData, 8);
	memcpy(bc5Block + 8, blockData, 8);
	float rgOutput[4 * 4 * 2];
	decodeBC5Block_SNORM(bc5Block, rgOutput);
	for (sint32 i = 0; i < 4 * 4; i++)
		rOutput[i] = rgOutput[i * 2];
}

using TextureDecoder_BC1_To_RGBA8 = TextureDecoder_BC_To_8Bit<8, 4, 4, false, decodeBC1Block, TextureDecoder_BC1>;
using TextureDecoder_BC2_To_RGBA8 = TextureDecoder_BC_To_8Bit<16, 4, 4, false, decodeBC2Block_UNORM, TextureDecoder_BC2>;
using TextureDecoder_BC3_To_RGBA8 = TextureDecoder_BC_To_8Bit<16, 4, 4, false, decodeBC3Block_UNORM, TextureDecoder_BC3>;
using TextureDecoder_BC4_UNORM_To_R8 = TextureDecoder_BC_To_8Bit<8, 1, 1, false, decodeBC4Block_UNORM, TextureDecoder_BC4>;
using TextureDecoder_BC4_SNORM_To_R8 = TextureDecoder_BC_To_8Bit<8, 1, 1, true, _decodeBC4Block_SNORM, TextureDecoder_BC4>;
using TextureDecoder_BC5_UNORM_To_RG8 = TextureDecoder_BC_To_8Bit<16, 2, 2, false, decodeBC5Block_UNORM, TextureDecoder_BC5>;
using TextureDecoder_BC5_SNORM_To_RG8 = TextureDecoder_BC_To_8Bit<16, 2, 2, true, decodeBC5Block_SNORM, TextureDecoder_BC5>;

// not available on every iPhone/iPad GPU
static bool SupportsBCTextures()
{
	static const bool s_supported = [] {
		MTL::Device* device = MTL::CreateSystemDefaultDevice();
		const bool supported = device->supportsBCTextureCompression();
		device->release();
		return supported;
	}();
	return s_supported;
}

namespace CemuIOS
{
	void AddTextureFormatFallbacks()
	{
		if (SupportsBCTextures())
			return;
		auto setFallback = [](Latte::E_GX2SURFFMT format, MTL::PixelFormat pixelFormat, size_t bytesPerTexel, TextureDecoder* decoder)
		{
			MTL_COLOR_FORMAT_TABLE[format] = {pixelFormat, MetalDataType::FLOAT, bytesPerTexel, {1, 1}, false, decoder, true};
		};
		setFallback(Latte::E_GX2SURFFMT::BC1_UNORM, MTL::PixelFormatRGBA8Unorm, 4, TextureDecoder_BC1_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC1_SRGB, MTL::PixelFormatRGBA8Unorm_sRGB, 4, TextureDecoder_BC1_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC2_UNORM, MTL::PixelFormatRGBA8Unorm, 4, TextureDecoder_BC2_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC2_SRGB, MTL::PixelFormatRGBA8Unorm_sRGB, 4, TextureDecoder_BC2_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC3_UNORM, MTL::PixelFormatRGBA8Unorm, 4, TextureDecoder_BC3_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC3_SRGB, MTL::PixelFormatRGBA8Unorm_sRGB, 4, TextureDecoder_BC3_To_RGBA8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC4_UNORM, MTL::PixelFormatR8Unorm, 1, TextureDecoder_BC4_UNORM_To_R8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC4_SNORM, MTL::PixelFormatR8Snorm, 1, TextureDecoder_BC4_SNORM_To_R8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC5_UNORM, MTL::PixelFormatRG8Unorm, 2, TextureDecoder_BC5_UNORM_To_RG8::getInstance());
		setFallback(Latte::E_GX2SURFFMT::BC5_SNORM, MTL::PixelFormatRG8Snorm, 2, TextureDecoder_BC5_SNORM_To_RG8::getInstance());
	}

	bool CanCopyTexture(const LatteTexture* src, const LatteTexture* dst)
	{
		if (SupportsBCTextures() || Latte::IsCompressedFormat(src->format) == Latte::IsCompressedFormat(dst->format))
			return true;
		// BC textures are stored decompressed on this GPU, so blocks cannot be reinterpreted as texels of another format
		cemuLog_logOnce(LogType::Force, "Metal: Skipped copy between compressed and uncompressed texture because the GPU does not support BC formats");
		return false;
	}

	void WaitWhileInBackground()
	{
		// this holds the GPU thread. The emulated CPU stalls once it waits for the next flip
		while (!WindowSystem::GetWindowInfo().app_active)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}

	void UpdateScreenArea(int32_t& x, int32_t& y, int32_t& width, int32_t& height, bool padView, bool& clearBackground)
	{
		sint32 fullWidth, fullHeight;
		LatteRenderTarget_getScreenImageArea(&x, &y, &width, &height, &fullWidth, &fullHeight, padView);
		clearBackground = width != fullWidth || height != fullHeight;
	}
}
