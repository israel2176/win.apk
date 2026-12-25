// ndk_image_decoder.h -- the NDK's AImageDecoder and the rest of libjnigraphics (AndroidBitmap_compress,
// AndroidBitmap_getDataSpace, AndroidBitmap_getHardwareBuffer) for an app's native code, on the graphics DLL's AOSP
// code (hwui_build/glue/ndk_graphics.cpp). The pixel functions are src/jnigraphics.cpp's.

#pragma once

namespace winapk::host {

// The guest-callable functions, by name; null for other names, and without the graphics DLL.
void* ndk_image_decoder_resolve(const char* name);

}  // namespace winapk::host
