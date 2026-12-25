// hwui_host.h -- the host's side of the graphics DLL's compositor (windows/hwui_build/glue/
// hwui_host_api.h): the app's windows are composed on the GPU by HWUI's render thread into the
// host window, as SurfaceFlinger composes layers. The host tells it where the display goes in the
// window and is told of every frame shown; what the host still has as pixels (an app's native GL
// or video surface, read back; a SurfaceView's software canvas) goes to the DLL as the layer under
// the windows.
#pragma once

#include <cstdint>

struct WinApkHwuiPlace;  // hwui_host_api.h

namespace winapk::host {

// Binds the DLL's compositor to the host window (aosp_gfx_load's, once the DLL is loaded). False
// when the DLL has none (a test's other runtime): the window then shows the frames the host has.
bool hwui_attach();
// Whether the DLL composes the window.
bool hwui_active();
// Compose again (the window was resized, exposed or restored).
void hwui_recompose();
// The host's own frame, under the app's windows (0xAARRGGBB, top row first); null drops it.
void hwui_host_layer(const uint32_t* argb, int w, int h);
// The same over the app's windows (a setZOrderOnTop surface); alpha 0 where nothing is.
void hwui_host_layer_above(const uint32_t* argb, int w, int h);
// A SurfaceView's frame as pixels, at its own size (null: the surface is gone), and where the surfaces are:
// layers of the compositor's, stretched over their views on the GPU.
void hwui_surface(int key, const uint32_t* argb, int w, int h);
void hwui_surface_places(const WinApkHwuiPlace* places, int count);
// An app's GL frames as textures (gl/shared_frames.h): `handles` the Direct3D share handles of `count`
// buffers of w x h px, bottom row first, of the ANGLE config with that EGL_CONFIG_ID. A stream's id, or
// 0 where the DLL's device cannot open them.
int hwui_shared_open(void* const* handles, int count, int w, int h, int config_id);
// No frame comes any more; the last one stays while it is shown.
void hwui_shared_close(int id);
// The buffer to draw the next frame into, which nothing draws from; -1 for none.
int hwui_shared_dequeue(int id);
// Its bottom left w x h px are the frame now: under the app's windows, or over them, in the place of
// hwui_host_layer's (_above's).
void hwui_shared_queue(int id, int index, int w, int h, bool above);
// The app's display in px (the window manager's); false before the first windows.
bool hwui_display_size(int* w, int* h);

}  // namespace winapk::host
