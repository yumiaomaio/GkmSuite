#pragma once

#include <d3d11.h>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

// Leave device_context null so FFmpeg creates its own context instead of racing with the game's immediate context.
AVBufferRef* CreateD3d11DeviceContext(ID3D11Device* device);

AVBufferRef* CreateD3d11FramesContext(
    AVBufferRef* deviceRef, AVPixelFormat swFormat, int width, int height, UINT* acceptedBindFlags = nullptr
);

} // namespace record::encode
