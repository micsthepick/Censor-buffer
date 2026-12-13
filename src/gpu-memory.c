/*
Censor Buffer
Copyright (C) 2026 micsthepick <micsthepick@gmail.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "gpu-memory.h"

#include <graphics/graphics.h>

#if defined(_WIN32)

#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_4.h>

/* DXGI's budget for this process minus what it already uses, which accounts for other programs. */
bool cb_gpu_free_bytes(uint64_t *free_bytes)
{
	if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11)
		return false;
	ID3D11Device *device = gs_get_device_obj();
	if (!device)
		return false;

	bool ok = false;
	IDXGIDevice *dxgi_device = NULL;
	IDXGIAdapter *adapter = NULL;
	IDXGIAdapter3 *adapter3 = NULL;
	if (SUCCEEDED(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device)) &&
	    SUCCEEDED(IDXGIDevice_GetAdapter(dxgi_device, &adapter)) &&
	    SUCCEEDED(IDXGIAdapter_QueryInterface(adapter, &IID_IDXGIAdapter3, (void **)&adapter3))) {
		DXGI_QUERY_VIDEO_MEMORY_INFO info;
		if (SUCCEEDED(
			    IDXGIAdapter3_QueryVideoMemoryInfo(adapter3, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
			*free_bytes = info.Budget > info.CurrentUsage ? info.Budget - info.CurrentUsage : 0;
			ok = true;
		}
	}
	if (adapter3)
		IDXGIAdapter3_Release(adapter3);
	if (adapter)
		IDXGIAdapter_Release(adapter);
	if (dxgi_device)
		IDXGIDevice_Release(dxgi_device);
	return ok;
}

#elif defined(__linux__) || defined(__FreeBSD__)

#include <dlfcn.h>

#define GL_NO_ERROR 0
#define GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX 0x9049 /* GL_NVX_gpu_memory_info, in KiB */
#define TEXTURE_FREE_MEMORY_ATI 0x87FC                      /* GL_ATI_meminfo, [0] is the free pool in KiB */

typedef void (*get_integerv_fn)(unsigned int pname, int *data);
typedef unsigned int (*get_error_fn)(void);
typedef void *(*get_proc_address_fn)(const char *name);

/*
 * OBS draws through EGL on Linux, so the current context's functions come from eglGetProcAddress. libobs-opengl
 * already has libEGL loaded; RTLD_NOLOAD only finds it, and fails rather than load a second copy.
 */
static bool load_gl(get_integerv_fn *get_integerv, get_error_fn *get_error)
{
	void *egl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_NOLOAD);
	if (!egl)
		return false;
	get_proc_address_fn get_proc = (get_proc_address_fn)dlsym(egl, "eglGetProcAddress");
	*get_integerv = get_proc ? (get_integerv_fn)get_proc("glGetIntegerv") : NULL;
	*get_error = get_proc ? (get_error_fn)get_proc("glGetError") : NULL;
	dlclose(egl);
	return *get_integerv && *get_error;
}

/* The query succeeds only if the driver has the extension; otherwise it raises GL_INVALID_ENUM. */
static bool query_kib(get_integerv_fn get_integerv, get_error_fn get_error, unsigned int pname, uint64_t *out)
{
	int values[4] = {-1, -1, -1, -1};
	while (get_error() != GL_NO_ERROR)
		;
	get_integerv(pname, values);
	if (get_error() != GL_NO_ERROR || values[0] < 0)
		return false;
	*out = (uint64_t)values[0] * 1024;
	return true;
}

bool cb_gpu_free_bytes(uint64_t *free_bytes)
{
	if (gs_get_device_type() != GS_DEVICE_OPENGL)
		return false;
	get_integerv_fn get_integerv;
	get_error_fn get_error;
	if (!load_gl(&get_integerv, &get_error))
		return false;
	return query_kib(get_integerv, get_error, GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, free_bytes) ||
	       query_kib(get_integerv, get_error, TEXTURE_FREE_MEMORY_ATI, free_bytes);
}

#else

/* macOS shares memory between the CPU and GPU, and Metal's budget isn't reachable from here. */
bool cb_gpu_free_bytes(uint64_t *free_bytes)
{
	(void)free_bytes;
	return false;
}

#endif
