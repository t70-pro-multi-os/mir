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

#ifndef MIR_GRAPHICS_ANDROID_HWC2_DEVICE_API_H_
#define MIR_GRAPHICS_ANDROID_HWC2_DEVICE_API_H_

#include <hybris/hwc2/hwc2_compatibility_layer.h>
#include <memory>
#include <vector>

namespace mir
{
namespace graphics
{
namespace android
{

/*
 * The per-frame calls of the libhybris hwc2_compat layer that composing a
 * display uses, behind an interface so that the composition logic can be
 * tested against a fake device.
 *
 * Every call that takes a fence fd takes ownership of it, as the
 * hwc2_compat functions do. Calls that hand out fence fds give them to the
 * caller.
 */
class Hwc2DeviceApi
{
public:
    virtual ~Hwc2DeviceApi() = default;

    virtual hwc2_compat_layer_t* create_layer(hwc2_compat_display_t* display) = 0;
    virtual void destroy_layer(hwc2_compat_display_t* display, hwc2_compat_layer_t* layer) = 0;

    virtual hwc2_error_t set_composition_type(hwc2_compat_layer_t* layer, int32_t type) = 0;
    virtual hwc2_error_t set_blend_mode(hwc2_compat_layer_t* layer, int32_t mode) = 0;
    virtual hwc2_error_t set_buffer(
        hwc2_compat_layer_t* layer, ANativeWindowBuffer* buffer, int acquire_fence) = 0;
    virtual hwc2_error_t set_source_crop(
        hwc2_compat_layer_t* layer, float left, float top, float right, float bottom) = 0;
    virtual hwc2_error_t set_display_frame(
        hwc2_compat_layer_t* layer, int32_t left, int32_t top, int32_t right, int32_t bottom) = 0;
    virtual hwc2_error_t set_visible_region(
        hwc2_compat_layer_t* layer, int32_t left, int32_t top, int32_t right, int32_t bottom) = 0;
    virtual hwc2_error_t set_plane_alpha(hwc2_compat_layer_t* layer, float alpha) = 0;
    virtual hwc2_error_t set_transform(hwc2_compat_layer_t* layer, int32_t transform) = 0;

    /*
     * Not every Halium system image's libhwc2_compat_layer has these two:
     * without z-order only one layer can go to the device, and without the
     * list of changed types a frame whose validation changes anything is
     * composed by the client as a whole.
     */
    virtual bool can_set_z_order() const = 0;
    virtual hwc2_error_t set_z_order(hwc2_compat_layer_t* layer, uint32_t z) = 0;
    virtual bool can_get_changed_composition_types() const = 0;
    /* types[i] is the type the device chose for layers[i] instead of the
     * requested one, or HWC2_COMPOSITION_INVALID where it kept the request. */
    virtual hwc2_error_t get_changed_composition_types(
        hwc2_compat_display_t* display,
        std::vector<hwc2_compat_layer_t*> const& layers,
        std::vector<int32_t>& types) = 0;

    virtual hwc2_error_t validate(
        hwc2_compat_display_t* display, uint32_t* num_types, uint32_t* num_requests) = 0;
    virtual hwc2_error_t accept_changes(hwc2_compat_display_t* display) = 0;
    virtual hwc2_error_t set_client_target(
        hwc2_compat_display_t* display, ANativeWindowBuffer* buffer, int acquire_fence) = 0;
    virtual hwc2_error_t present(hwc2_compat_display_t* display, int* present_fence) = 0;
    /* fences[i] is the release fence of layers[i] from the last present, or -1. */
    virtual hwc2_error_t release_fences(
        hwc2_compat_display_t* display,
        std::vector<hwc2_compat_layer_t*> const& layers,
        std::vector<int>& fences) = 0;

protected:
    Hwc2DeviceApi() = default;
    Hwc2DeviceApi(Hwc2DeviceApi const&) = delete;
    Hwc2DeviceApi& operator=(Hwc2DeviceApi const&) = delete;
};

/* The libhybris implementation; resolves the optional calls at creation. */
std::shared_ptr<Hwc2DeviceApi> make_hybris_hwc2_device_api();

}
}
}

#endif /* MIR_GRAPHICS_ANDROID_HWC2_DEVICE_API_H_ */
