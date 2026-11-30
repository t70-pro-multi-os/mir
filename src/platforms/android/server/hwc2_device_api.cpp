/*
 * Copyright © 2026 lexia lim
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3,
 * as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "hwc2_device_api.h"

#include <dlfcn.h>
#include <unistd.h>

#define MIR_LOG_COMPONENT "android/server"
#include "mir/log.h"

namespace mga = mir::graphics::android;

/* libhybris-common: the Android-side dynamic linker. */
extern "C"
{
void* android_dlopen(const char* filename, int flag);
void* android_dlsym(void* handle, const char* symbol);
}

namespace
{
/*
 * The Android-side library behind libhybris' libhwc2. Its calls that
 * libhybris does not wrap yet are resolved there directly, as libhybris'
 * own wrappers do; calling them through libhwc2 would crash on a system
 * image whose compat layer lacks them.
 */
char const* const compat_library = "libhwc2_compat_layer.so";

typedef hwc2_error_t (*SetZOrder)(hwc2_compat_layer_t*, uint32_t);
typedef hwc2_error_t (*GetChangedCompositionTypes)(
    hwc2_compat_display_t*, uint32_t, hwc2_compat_layer_t* const*, int32_t*);

class HybrisHwc2DeviceApi : public mga::Hwc2DeviceApi
{
public:
    HybrisHwc2DeviceApi()
    {
        if (auto handle = android_dlopen(compat_library, RTLD_LAZY))
        {
            set_z_order_fn = reinterpret_cast<SetZOrder>(
                android_dlsym(handle, "hwc2_compat_layer_set_z_order"));
            get_changed_types_fn = reinterpret_cast<GetChangedCompositionTypes>(
                android_dlsym(handle, "hwc2_compat_display_get_changed_composition_types"));
        }
        mir::log_info("HWC2 compat layer: z-order %s, changed composition types %s",
            set_z_order_fn ? "available" : "not available",
            get_changed_types_fn ? "available" : "not available");
    }

    hwc2_compat_layer_t* create_layer(hwc2_compat_display_t* display) override
    {
        return hwc2_compat_display_create_layer(display);
    }

    void destroy_layer(hwc2_compat_display_t* display, hwc2_compat_layer_t* layer) override
    {
        hwc2_compat_display_destroy_layer(display, layer);
    }

    hwc2_error_t set_composition_type(hwc2_compat_layer_t* layer, int32_t type) override
    {
        return hwc2_compat_layer_set_composition_type(layer, type);
    }

    hwc2_error_t set_blend_mode(hwc2_compat_layer_t* layer, int32_t mode) override
    {
        return hwc2_compat_layer_set_blend_mode(layer, mode);
    }

    hwc2_error_t set_buffer(
        hwc2_compat_layer_t* layer, ANativeWindowBuffer* buffer, int acquire_fence) override
    {
        /* One cache slot per layer: a new buffer replaces the previous one. */
        return hwc2_compat_layer_set_buffer(layer, 0, buffer, acquire_fence);
    }

    hwc2_error_t set_source_crop(
        hwc2_compat_layer_t* layer, float left, float top, float right, float bottom) override
    {
        return hwc2_compat_layer_set_source_crop(layer, left, top, right, bottom);
    }

    hwc2_error_t set_display_frame(
        hwc2_compat_layer_t* layer, int32_t left, int32_t top, int32_t right, int32_t bottom) override
    {
        return hwc2_compat_layer_set_display_frame(layer, left, top, right, bottom);
    }

    hwc2_error_t set_visible_region(
        hwc2_compat_layer_t* layer, int32_t left, int32_t top, int32_t right, int32_t bottom) override
    {
        return hwc2_compat_layer_set_visible_region(layer, left, top, right, bottom);
    }

    hwc2_error_t set_plane_alpha(hwc2_compat_layer_t* layer, float alpha) override
    {
        return hwc2_compat_layer_set_plane_alpha(layer, alpha);
    }

    hwc2_error_t set_transform(hwc2_compat_layer_t* layer, int32_t transform) override
    {
        return hwc2_compat_layer_set_transform(layer, transform);
    }

    bool can_set_z_order() const override
    {
        return set_z_order_fn != nullptr;
    }

    hwc2_error_t set_z_order(hwc2_compat_layer_t* layer, uint32_t z) override
    {
        if (!set_z_order_fn)
            return HWC2_ERROR_UNSUPPORTED;
        return set_z_order_fn(layer, z);
    }

    bool can_get_changed_composition_types() const override
    {
        return get_changed_types_fn != nullptr;
    }

    hwc2_error_t get_changed_composition_types(
        hwc2_compat_display_t* display,
        std::vector<hwc2_compat_layer_t*> const& layers,
        std::vector<int32_t>& types) override
    {
        types.assign(layers.size(), HWC2_COMPOSITION_INVALID);
        if (!get_changed_types_fn)
            return HWC2_ERROR_UNSUPPORTED;
        return get_changed_types_fn(display, layers.size(), layers.data(), types.data());
    }

    hwc2_error_t validate(
        hwc2_compat_display_t* display, uint32_t* num_types, uint32_t* num_requests) override
    {
        return hwc2_compat_display_validate(display, num_types, num_requests);
    }

    hwc2_error_t accept_changes(hwc2_compat_display_t* display) override
    {
        return hwc2_compat_display_accept_changes(display);
    }

    hwc2_error_t set_client_target(
        hwc2_compat_display_t* display, ANativeWindowBuffer* buffer, int acquire_fence) override
    {
        return hwc2_compat_display_set_client_target(
            display, /* slot */ 0, buffer, acquire_fence, HAL_DATASPACE_UNKNOWN);
    }

    hwc2_error_t present(hwc2_compat_display_t* display, int* present_fence) override
    {
        int32_t fence = -1;
        auto const error = hwc2_compat_display_present(display, &fence);
        *present_fence = fence;
        return error;
    }

    hwc2_error_t release_fences(
        hwc2_compat_display_t* display,
        std::vector<hwc2_compat_layer_t*> const& layers,
        std::vector<int>& fences) override
    {
        fences.assign(layers.size(), -1);
        hwc2_compat_out_fences_t* out_fences = nullptr;
        auto const error = hwc2_compat_display_get_release_fences(display, &out_fences);
        if (error != HWC2_ERROR_NONE || !out_fences)
            return error;
        for (size_t i = 0; i < layers.size(); i++)
            fences[i] = hwc2_compat_out_fences_get_fence(out_fences, layers[i]);
        hwc2_compat_out_fences_destroy(out_fences);
        return HWC2_ERROR_NONE;
    }

private:
    SetZOrder set_z_order_fn{nullptr};
    GetChangedCompositionTypes get_changed_types_fn{nullptr};
};
}

std::shared_ptr<mga::Hwc2DeviceApi> mga::make_hybris_hwc2_device_api()
{
    return std::make_shared<HybrisHwc2DeviceApi>();
}
