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

#ifndef MIR_GRAPHICS_ANDROID_HWC2_DISPLAY_COMPOSITION_H_
#define MIR_GRAPHICS_ANDROID_HWC2_DISPLAY_COMPOSITION_H_

#include "hwc2_device_api.h"
#include "mir/geometry/size.h"
#include <memory>
#include <string>
#include <vector>

namespace mir
{
namespace graphics
{
class Buffer;

namespace android
{
class LayerList;

/*
 * Whether HWC2 displays may hand layers to the device (overlay planes)
 * instead of composing everything into the client target with GL. Off by
 * default. The first of these that is set decides:
 *   - the environment variable MIR_ANDROID_HWC2_DEVICE_COMPOSITION,
 *   - the deviceinfo property MirAndroidPlatformHwc2DeviceComposition,
 *     (each 0/false/no/off or anything else for on),
 *   - the toggle file hwc2_device_composition_toggle: there = on.
 * The toggle sits in a writable place, so that device composition can be
 * tried, and taken back, without touching the read-only system.
 */
extern char const* const hwc2_device_composition_toggle;

struct Hwc2DeviceCompositionChoice
{
    bool on;
    std::string reason;   /* what decided, for the log */
};

/* The precedence alone; null where a setting is absent. */
Hwc2DeviceCompositionChoice choose_hwc2_device_composition(
    char const* environment, char const* deviceinfo,
    std::string const& toggle, bool toggle_present);

Hwc2DeviceCompositionChoice hwc2_device_composition_requested(
    std::string const& toggle = hwc2_device_composition_toggle);

/*
 * The HWC2 composition of one display, frame by frame.
 *
 * HwcDevice drives it in HWC 1 terms through the display's LayerList: the
 * renderables come first in the list, each with its buffer, position and
 * blending, followed by the framebuffer target. prepare() gives the
 * renderables HWC2 layers and lets the device validate them; the ones the
 * device takes are marked HWC_OVERLAY in the list's native (HWC 1)
 * representation, so that HwcDevice renders only the others into the client
 * target. present() then passes the acquire fences and the client target,
 * presents, and puts each layer's release fence on the buffer the device
 * scanned out until then.
 *
 * Without renderables (Mir composed the frame with GL itself), with device
 * composition off, or when the device fails, the display has one full-screen
 * client layer and the client target holds everything, as before.
 */
class Hwc2DisplayComposition
{
public:
    Hwc2DisplayComposition(
        std::shared_ptr<Hwc2DeviceApi> const& api,
        hwc2_compat_display_t* display,
        bool device_composition);
    ~Hwc2DisplayComposition();

    void prepare(LayerList& list, geometry::Size const& client_target_size);
    /* The present fence, which the caller owns, or -1. */
    int present(LayerList& list);

    /* Off after max_consecutive_failures failed device frames in a row. */
    bool device_composition() const;
    static unsigned const max_consecutive_failures{3};

private:
    Hwc2DisplayComposition(Hwc2DisplayComposition const&) = delete;
    Hwc2DisplayComposition& operator=(Hwc2DisplayComposition const&) = delete;

    struct Geometry
    {
        int32_t blend_mode;
        int32_t frame[4];
        float crop[4];
        float plane_alpha;
        int32_t transform;
        uint32_t z;
        bool operator==(Geometry const& other) const;
    };

    struct Layer
    {
        hwc2_compat_layer_t* hwc2;
        int32_t type{0};          /* the composition type last requested */
        bool geometry_set{false};
        Geometry geometry{};      /* the geometry last set */
        /* The buffer last given to the device, held so that it cannot be
         * freed and its address reused by a buffer the device has not seen. */
        std::shared_ptr<Buffer> latched;
        /* The buffer the device scanned out from this layer in the last
         * presented frame: it gets the layer's release fence when replaced. */
        std::shared_ptr<Buffer> onscreen;
    };

    enum class Mode { client_only, device };

    bool resize_layers(size_t count);
    bool prepare_device(LayerList& list, size_t renderables);
    void prepare_client_only(LayerList& list, geometry::Size const& client_target_size);
    hwc2_error_t set_type(Layer& layer, int32_t type);
    hwc2_error_t set_geometry(Layer& layer, Geometry const& geometry);
    int present_device(LayerList& list);
    int present_client_only(LayerList& list);
    void release_onscreen_buffers(int present_fence, std::vector<int>& release_fences);
    void update_client_target(std::shared_ptr<Buffer> const& target, int present_fence);
    void device_failure(char const* what, hwc2_error_t error);

    std::shared_ptr<Hwc2DeviceApi> const api;
    hwc2_compat_display_t* const display;
    bool device_composition_on;
    unsigned consecutive_failures{0};
    unsigned failures_logged{0};
    /* Frames in a row in which the device refused every layer, and frames
     * still to compose with GL without asking it after that. */
    unsigned refused_frames{0};
    unsigned backoff_frames{0};

    std::vector<Layer> layers;
    Mode mode{Mode::client_only};
    /* This frame's composition type and device buffer of each layer. */
    std::vector<int32_t> frame_types;
    std::vector<std::shared_ptr<Buffer>> frame_buffers;
    size_t frame_client_layers{0};
    /* Buffers that destroyed layers showed until this frame. */
    std::vector<std::shared_ptr<Buffer>> retired;
    std::shared_ptr<Buffer> onscreen_client_target;
};

}
}
}

#endif /* MIR_GRAPHICS_ANDROID_HWC2_DISPLAY_COMPOSITION_H_ */
