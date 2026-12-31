// Replaces MetalLayerHandle.cpp, MetalLayer.mm and MetalView.mm of src/Cafe/HW/Latte/Renderer.
// The layer belongs to the MTKView of the host app. The bridge configures it on the main thread, so nothing is changed here.

#include "Cafe/HW/Latte/Renderer/Metal/MetalLayerHandle.h"
#include "gui/interface/WindowSystem.h"

MetalLayerHandle::MetalLayerHandle(MTL::Device* device, const Vector2i& size, bool mainWindow)
	: m_layerScaleX(1.0f), m_layerScaleY(1.0f) // sizes are already in pixels
{
	auto& windowInfo = WindowSystem::GetWindowInfo();
	m_layer = static_cast<CA::MetalLayer*>((mainWindow ? windowInfo.window_main : windowInfo.window_pad).surface);
	if (m_layer)
		m_layer->retain();
}

MetalLayerHandle::~MetalLayerHandle()
{
	if (m_layer)
		m_layer->release();
}

void MetalLayerHandle::Resize(const Vector2i& size)
{
}

bool MetalLayerHandle::AcquireDrawable()
{
	if (!m_drawable)
		m_drawable = m_layer ? m_layer->nextDrawable() : nullptr;
	if (!m_drawable)
	{
		cemuLog_log(LogType::Force, "layer {} failed to acquire next drawable", (void*)this);
		return false;
	}

	// The view can be rotated or resized at any time, but a drawable keeps the size it was created with.
	// Lay out everything in this frame for the drawable that is really used
	auto& windowInfo = WindowSystem::GetWindowInfo();
	const bool isMainWindow = m_layer == windowInfo.window_main.surface;
	MTL::Texture* texture = m_drawable->texture();
	(isMainWindow ? windowInfo.phys_width : windowInfo.phys_pad_width) = (sint32)texture->width();
	(isMainWindow ? windowInfo.phys_height : windowInfo.phys_pad_height) = (sint32)texture->height();
	return true;
}

void MetalLayerHandle::PresentDrawable(MTL::CommandBuffer* commandBuffer)
{
	commandBuffer->presentDrawable(m_drawable);
	m_drawable = nullptr;
}
