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

#include "hwc2_display_composition.h"
#include "hwc_layerlist.h"
#include "native_buffer.h"
#include "wayland_native_buffer.h"
#include "mir/graphics/buffer.h"

#include <deviceinfo/deviceinfo.h>
#include <boost/throw_exception.hpp>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

#define MIR_LOG_COMPONENT "android/server"
#include "mir/log.h"

namespace mg = mir::graphics;
namespace mga = mir::graphics::android;
namespace geom = mir::geometry;

namespace
{
char const* error_name(hwc2_error_t error)
{
    switch (error)
    {
        case HWC2_ERROR_NONE: return "None";
        case HWC2_ERROR_BAD_CONFIG: return "BadConfig";
        case HWC2_ERROR_BAD_DISPLAY: return "BadDisplay";
        case HWC2_ERROR_BAD_LAYER: return "BadLayer";
        case HWC2_ERROR_BAD_PARAMETER: return "BadParameter";
        case HWC2_ERROR_HAS_CHANGES: return "HasChanges";
        case HWC2_ERROR_NO_RESOURCES: return "NoResources";
        case HWC2_ERROR_NOT_VALIDATED: return "NotValidated";
        case HWC2_ERROR_UNSUPPORTED: return "Unsupported";
        default: return "Unknown";
    }
}

bool validated(hwc2_error_t error)
{
    return error == HWC2_ERROR_NONE || error == HWC2_ERROR_HAS_CHANGES;
}

bool switch_on(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return std::tolower(c); });
    return !(value == "0" || value == "false" || value == "no" || value == "off");
}

/* The buffer's Android buffer, or null for a buffer of another kind. */
std::shared_ptr<mga::NativeBuffer> native_buffer_of(std::shared_ptr<mg::Buffer> const& buffer)
{
    if (!buffer)
        return nullptr;
    try
    {
        return std::dynamic_pointer_cast<mga::NativeBuffer>(buffer->native_buffer_handle());
    }
    catch (std::exception const&)
    {
        return nullptr;
    }
}

bool same_buffer(std::shared_ptr<mg::Buffer> const& a, std::shared_ptr<mg::Buffer> const& b)
{
    auto const native_a = native_buffer_of(a);
    auto const native_b = native_buffer_of(b);
    return native_a && native_b && native_a->handle() == native_b->handle();
}

int dup_fence(int fence)
{
    return fence >= 0 ? dup(fence) : -1;
}

/* Gives the buffer a fence to wait on before it is written to again. */
void guard(std::shared_ptr<mg::Buffer> const& buffer, int fence)
{
    mga::NativeFence native_fence = fence;
    if (auto const native = native_buffer_of(buffer))
        native->update_usage(native_fence, mga::BufferAccess::read);
    /* update_usage() takes the fence and leaves -1 */
    if (native_fence >= 0)
        close(native_fence);
}

int32_t blend_mode(int32_t hwc1_blending)
{
    switch (hwc1_blending)
    {
        case HWC_BLENDING_PREMULT: return HWC2_BLEND_MODE_PREMULTIPLIED;
        case HWC_BLENDING_COVERAGE: return HWC2_BLEND_MODE_COVERAGE;
        default: return HWC2_BLEND_MODE_NONE;
    }
}

/* Failures logged before the log falls silent until device composition goes off. */
unsigned const max_failures_logged{10};
/* A frame the device refused entirely this many times in a row ... */
unsigned const max_refused_frames{3};
/* ... and the next this many frames are composed by GL without asking it. */
unsigned const refused_backoff_frames{60};
}

char const* const mga::hwc2_device_composition_toggle{
    "/var/lib/lomiri-system-compositor/hwc2-device-composition"};

mga::Hwc2DeviceCompositionChoice mga::choose_hwc2_device_composition(
    char const* environment, char const* deviceinfo,
    std::string const& toggle, bool toggle_present)
{
    if (environment)
        return {switch_on(environment),
            std::string{"MIR_ANDROID_HWC2_DEVICE_COMPOSITION="} + environment};
    if (deviceinfo)
        return {switch_on(deviceinfo),
            std::string{"deviceinfo MirAndroidPlatformHwc2DeviceComposition: "} + deviceinfo};
    if (toggle_present)
        return {true, toggle + " is there"};
    return {false, "the default; " + toggle + " turns it on"};
}

mga::Hwc2DeviceCompositionChoice mga::hwc2_device_composition_requested(std::string const& toggle)
{
    char const* const property = "MirAndroidPlatformHwc2DeviceComposition";
    DeviceInfo device_info{DeviceInfo::PrintMode::Error};
    bool const has_deviceinfo = device_info.contains(property);
    std::string const deviceinfo = has_deviceinfo ? device_info.get(property, "") : "";

    return choose_hwc2_device_composition(
        getenv("MIR_ANDROID_HWC2_DEVICE_COMPOSITION"),
        has_deviceinfo ? deviceinfo.c_str() : nullptr,
        toggle,
        access(toggle.c_str(), F_OK) == 0);
}

bool mga::Hwc2DisplayComposition::Geometry::operator==(Geometry const& other) const
{
    return blend_mode == other.blend_mode &&
        std::equal(std::begin(frame), std::end(frame), std::begin(other.frame)) &&
        std::equal(std::begin(crop), std::end(crop), std::begin(other.crop)) &&
        plane_alpha == other.plane_alpha &&
        transform == other.transform &&
        z == other.z;
}

mga::Hwc2DisplayComposition::Hwc2DisplayComposition(
    std::shared_ptr<Hwc2DeviceApi> const& api,
    hwc2_compat_display_t* display,
    bool device_composition) :
    api{api},
    display{display},
    device_composition_on{device_composition}
{
}

mga::Hwc2DisplayComposition::~Hwc2DisplayComposition()
{
    for (auto& layer : layers)
        api->destroy_layer(display, layer.hwc2);
}

bool mga::Hwc2DisplayComposition::device_composition() const
{
    return device_composition_on;
}

void mga::Hwc2DisplayComposition::prepare(LayerList& list, geom::Size const& client_target_size)
{
    auto const renderables = list.renderable_count();
    bool const try_device =
        device_composition_on &&
        renderables > 0 &&
        /* without z-order the stacking of several layers is undefined */
        (renderables == 1 || api->can_set_z_order());

    if (try_device && backoff_frames > 0)
    {
        backoff_frames--;
    }
    else if (try_device && prepare_device(list, renderables))
    {
        return;
    }
    prepare_client_only(list, client_target_size);
}

bool mga::Hwc2DisplayComposition::resize_layers(size_t count)
{
    while (layers.size() > count)
    {
        auto& layer = layers.back();
        if (layer.onscreen)
            retired.push_back(std::move(layer.onscreen));
        api->destroy_layer(display, layer.hwc2);
        layers.pop_back();
    }
    while (layers.size() < count)
    {
        auto const hwc2 = api->create_layer(display);
        if (!hwc2)
            return false;
        Layer layer;
        layer.hwc2 = hwc2;
        layers.push_back(std::move(layer));
    }
    return true;
}

hwc2_error_t mga::Hwc2DisplayComposition::set_type(Layer& layer, int32_t type)
{
    if (layer.type == type)
        return HWC2_ERROR_NONE;
    auto const error = api->set_composition_type(layer.hwc2, type);
    if (error == HWC2_ERROR_NONE)
        layer.type = type;
    return error;
}

hwc2_error_t mga::Hwc2DisplayComposition::set_geometry(Layer& layer, Geometry const& g)
{
    bool const all = !layer.geometry_set;
    auto const& old = layer.geometry;
    auto error = HWC2_ERROR_NONE;

    if (all || old.blend_mode != g.blend_mode)
        error = api->set_blend_mode(layer.hwc2, g.blend_mode);
    if (!error && (all || !std::equal(std::begin(g.frame), std::end(g.frame), std::begin(old.frame))))
    {
        error = api->set_display_frame(layer.hwc2, g.frame[0], g.frame[1], g.frame[2], g.frame[3]);
        if (!error)
            error = api->set_visible_region(layer.hwc2, g.frame[0], g.frame[1], g.frame[2], g.frame[3]);
    }
    if (!error && (all || !std::equal(std::begin(g.crop), std::end(g.crop), std::begin(old.crop))))
        error = api->set_source_crop(layer.hwc2, g.crop[0], g.crop[1], g.crop[2], g.crop[3]);
    if (!error && (all || old.plane_alpha != g.plane_alpha))
        error = api->set_plane_alpha(layer.hwc2, g.plane_alpha);
    if (!error && (all || old.transform != g.transform))
        error = api->set_transform(layer.hwc2, g.transform);
    if (!error && api->can_set_z_order() && (all || old.z != g.z))
        error = api->set_z_order(layer.hwc2, g.z);

    if (error)
    {
        /* send everything again next time */
        layer.geometry_set = false;
        return error;
    }
    layer.geometry = g;
    layer.geometry_set = true;
    return HWC2_ERROR_NONE;
}

bool mga::Hwc2DisplayComposition::prepare_device(LayerList& list, size_t renderables)
{
    if (!resize_layers(renderables))
    {
        device_failure("creating a layer", HWC2_ERROR_NO_RESOURCES);
        return false;
    }

    auto const native = list.native_list();
    std::vector<hwc2_compat_layer_t*> hwc2_layers(renderables);
    frame_types.assign(renderables, HWC2_COMPOSITION_CLIENT);
    frame_buffers.assign(renderables, nullptr);
    size_t device_requests{0};

    size_t i = 0;
    for (auto& entry : list)
    {
        if (i == renderables)
            break;

        auto& layer = layers[i];
        auto const& hwc1 = native->hwLayers[i];
        auto const buffer = entry.layer.buffer();
        auto const native_buffer = native_buffer_of(buffer);
        int32_t const type = native_buffer ? HWC2_COMPOSITION_DEVICE : HWC2_COMPOSITION_CLIENT;

        Geometry const geometry{
            blend_mode(hwc1.blending),
            {hwc1.displayFrame.left, hwc1.displayFrame.top,
             hwc1.displayFrame.right, hwc1.displayFrame.bottom},
            {hwc1.sourceCropf.left, hwc1.sourceCropf.top,
             hwc1.sourceCropf.right, hwc1.sourceCropf.bottom},
            hwc1.planeAlpha / 255.0f,
            static_cast<int32_t>(hwc1.transform),
            static_cast<uint32_t>(i)};

        if (auto const error = set_type(layer, type))
        {
            device_failure("setting a composition type", error);
            return false;
        }
        if (auto const error = set_geometry(layer, geometry))
        {
            device_failure("setting a layer's geometry", error);
            return false;
        }
        if (native_buffer && !same_buffer(layer.latched, buffer))
        {
            /* The acquire fence follows in present(), once HwcDevice has it. */
            if (auto const error = api->set_buffer(layer.hwc2, native_buffer->anwb(), -1))
            {
                device_failure("setting a layer's buffer", error);
                return false;
            }
            layer.latched = buffer;
        }

        frame_types[i] = type;
        if (native_buffer)
        {
            frame_buffers[i] = buffer;
            device_requests++;
        }
        hwc2_layers[i] = layer.hwc2;
        i++;
    }
    if (i != renderables)
    {
        device_failure("matching the layer list", HWC2_ERROR_BAD_LAYER);
        return false;
    }

    uint32_t num_types{0};
    uint32_t num_requests{0};
    auto error = api->validate(display, &num_types, &num_requests);
    if (!validated(error))
    {
        device_failure("validate", error);
        return false;
    }

    if (num_types > 0)
    {
        bool applied{false};
        if (api->can_get_changed_composition_types())
        {
            std::vector<int32_t> changed;
            error = api->get_changed_composition_types(display, hwc2_layers, changed);
            if (error == HWC2_ERROR_NONE && changed.size() == renderables)
            {
                applied = true;
                for (size_t k = 0; k < renderables; k++)
                {
                    if (changed[k] == HWC2_COMPOSITION_INVALID || changed[k] == frame_types[k])
                        continue;
                    if (changed[k] == HWC2_COMPOSITION_CLIENT)
                        frame_types[k] = HWC2_COMPOSITION_CLIENT;
                    else if (changed[k] == HWC2_COMPOSITION_DEVICE && frame_buffers[k])
                        frame_types[k] = HWC2_COMPOSITION_DEVICE;
                    else
                        applied = false; /* a type this frame cannot give it */
                }
            }
        }

        if (!applied)
        {
            /* Not knowing what it changed, give the device the whole frame
             * as the client target, which it always takes. */
            for (size_t k = 0; k < renderables; k++)
            {
                if (auto const e = set_type(layers[k], HWC2_COMPOSITION_CLIENT))
                {
                    device_failure("setting a composition type", e);
                    return false;
                }
                frame_types[k] = HWC2_COMPOSITION_CLIENT;
            }
            num_types = 0;
            num_requests = 0;
            error = api->validate(display, &num_types, &num_requests);
            if (!validated(error))
            {
                device_failure("validate", error);
                return false;
            }
        }
    }

    if (num_types > 0 || num_requests > 0)
    {
        error = api->accept_changes(display);
        if (error != HWC2_ERROR_NONE)
        {
            device_failure("accept changes", error);
            return false;
        }
    }

    frame_client_layers = 0;
    for (size_t k = 0; k < renderables; k++)
    {
        bool const device = frame_types[k] == HWC2_COMPOSITION_DEVICE;
        native->hwLayers[k].compositionType = device ? HWC_OVERLAY : HWC_FRAMEBUFFER;
        /* what the device holds now, so that the next frame asks again */
        layers[k].type = frame_types[k];
        if (!device)
            frame_client_layers++;
    }

    if (device_requests > 0 && frame_client_layers == renderables)
    {
        if (++refused_frames >= max_refused_frames)
        {
            refused_frames = 0;
            backoff_frames = refused_backoff_frames;
        }
    }
    else
    {
        refused_frames = 0;
    }

    mode = Mode::device;
    return true;
}

void mga::Hwc2DisplayComposition::prepare_client_only(LayerList& list, geom::Size const& size)
{
    if (!resize_layers(1))
        BOOST_THROW_EXCEPTION(std::runtime_error("prepare: could not create the client layer"));

    auto& layer = layers[0];
    int32_t const width = size.width.as_int();
    int32_t const height = size.height.as_int();
    Geometry const geometry{
        HWC2_BLEND_MODE_NONE,
        {0, 0, width, height},
        {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
        1.0f, 0, 0};

    auto error = set_type(layer, HWC2_COMPOSITION_CLIENT);
    if (!error)
        error = set_geometry(layer, geometry);
    if (error)
    {
        std::stringstream ss;
        ss << "prepare: setting up the client layer failed: " << error_name(error);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }

    uint32_t num_types{0};
    uint32_t num_requests{0};
    error = api->validate(display, &num_types, &num_requests);
    if (!validated(error))
    {
        std::stringstream ss;
        ss << "prepare: validate failed: " << error_name(error);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }

    error = api->accept_changes(display);
    if (error != HWC2_ERROR_NONE)
    {
        std::stringstream ss;
        ss << "prepare: acceptChanges failed: " << error_name(error);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }

    /* Everything for HwcDevice to render, including entries a previous
     * device frame marked HWC_OVERLAY that Mir's own GL frame left as they
     * were (the list keeps its entries while its length stays the same). */
    auto const native = list.native_list();
    for (size_t k = 0; k < native->numHwLayers; k++)
    {
        if (native->hwLayers[k].compositionType != HWC_FRAMEBUFFER_TARGET)
            native->hwLayers[k].compositionType = HWC_FRAMEBUFFER;
    }

    frame_types.assign(1, HWC2_COMPOSITION_CLIENT);
    frame_buffers.assign(1, nullptr);
    frame_client_layers = 1;
    mode = Mode::client_only;
}

int mga::Hwc2DisplayComposition::present(LayerList& list)
{
    if (mode == Mode::device)
        return present_device(list);
    return present_client_only(list);
}

int mga::Hwc2DisplayComposition::present_client_only(LayerList& list)
{
    auto const native = list.native_list();

    std::shared_ptr<mg::Buffer> target;
    int target_index{-1};
    int i{0};
    for (auto& entry : list)
    {
        if (entry.layer.type() == mga::LayerType::gl_rendered ||
            entry.layer.type() == mga::LayerType::framebuffer_target)
        {
            target = entry.layer.buffer();
            target_index = i;
        }
        i++;
    }

    if (!target)
    {
        mir::log_warning("Found no buffers for display, continuing without");
        return -1;
    }

    auto& acquire_fence = native->hwLayers[target_index].acquireFenceFd;
    auto const fence = acquire_fence;
    acquire_fence = -1;
    api->set_client_target(display, mga::to_native_buffer_checked(target->native_buffer_handle())->anwb(), fence);

    /* As before: some displays are not validated at this point. */
    uint32_t num_types{0};
    uint32_t num_requests{0};
    api->validate(display, &num_types, &num_requests);

    int present_fence{-1};
    if (auto const error = api->present(display, &present_fence))
    {
        /* Occasionally fails on some devices (found on lavender), but the
         * next try will likely succeed. */
        mir::log_warning("set: error during hwc display present. rc = %s", error_name(error));
        /* The display may still show a device layer's buffer: keep them. */
        for (auto& layer : layers)
            layer.latched = layer.onscreen;
    }
    else
    {
        std::vector<int> no_release_fences(layers.size(), -1);
        release_onscreen_buffers(present_fence, no_release_fences);
    }
    update_client_target(target, present_fence);
    return present_fence;
}

int mga::Hwc2DisplayComposition::present_device(LayerList& list)
{
    auto const native = list.native_list();
    auto const renderables = frame_types.size();

    for (size_t k = 0; k < renderables; k++)
    {
        auto& acquire_fence = native->hwLayers[k].acquireFenceFd;
        if (acquire_fence < 0)
            continue;
        auto const fence = acquire_fence;
        acquire_fence = -1;
        if (frame_types[k] == HWC2_COMPOSITION_DEVICE)
        {
            /* Again with its acquire fence: same buffer, so no new validation. */
            auto const native_buffer = native_buffer_of(frame_buffers[k]);
            if (auto const error = api->set_buffer(layers[k].hwc2, native_buffer->anwb(), fence))
                mir::log_warning("set: passing an acquire fence failed: %s", error_name(error));
        }
        else
        {
            close(fence);
        }
    }

    std::shared_ptr<mg::Buffer> target;
    int target_index{-1};
    for (size_t k = renderables; k < native->numHwLayers; k++)
    {
        if (native->hwLayers[k].compositionType == HWC_FRAMEBUFFER_TARGET)
            target_index = k;
    }
    if (target_index >= 0)
    {
        auto it = list.begin();
        std::advance(it, target_index);
        target = it->layer.buffer();
    }

    if (frame_client_layers > 0)
    {
        if (!target)
        {
            device_failure("finding the client target", HWC2_ERROR_BAD_LAYER);
            for (auto& layer : layers)
                layer.latched = layer.onscreen;
            return -1;
        }
        auto& acquire_fence = native->hwLayers[target_index].acquireFenceFd;
        auto const fence = acquire_fence;
        acquire_fence = -1;
        if (auto const error = api->set_client_target(
                display, mga::to_native_buffer_checked(target->native_buffer_handle())->anwb(), fence))
            mir::log_warning("set: setting the client target failed: %s", error_name(error));
    }
    else
    {
        /* Nothing for the client target: HwcDevice may still have given the
         * framebuffer target a fence. */
        target.reset();
        if (target_index >= 0 && native->hwLayers[target_index].acquireFenceFd >= 0)
        {
            close(native->hwLayers[target_index].acquireFenceFd);
            native->hwLayers[target_index].acquireFenceFd = -1;
        }
    }

    int present_fence{-1};
    auto error = api->present(display, &present_fence);
    if (error == HWC2_ERROR_NOT_VALIDATED)
    {
        uint32_t num_types{0};
        uint32_t num_requests{0};
        error = api->validate(display, &num_types, &num_requests);
        if (validated(error) && num_types == 0)
        {
            if (num_requests > 0)
                api->accept_changes(display);
            error = api->present(display, &present_fence);
        }
        else
        {
            /* It would compose the frame differently than it was rendered. */
            error = HWC2_ERROR_NOT_VALIDATED;
        }
    }

    if (error != HWC2_ERROR_NONE)
    {
        if (present_fence >= 0)
            close(present_fence);
        device_failure("present", error);
        /* The display still shows the previous frame: keep its buffers. */
        for (auto& layer : layers)
            layer.latched = layer.onscreen;
        return -1;
    }

    /* only a frame the device presented proves it works */
    consecutive_failures = 0;

    std::vector<hwc2_compat_layer_t*> hwc2_layers;
    for (auto const& layer : layers)
        hwc2_layers.push_back(layer.hwc2);
    std::vector<int> release_fences;
    if (api->release_fences(display, hwc2_layers, release_fences) != HWC2_ERROR_NONE ||
        release_fences.size() != layers.size())
    {
        for (auto fence : release_fences)
            if (fence >= 0)
                close(fence);
        release_fences.assign(layers.size(), -1);
    }

    release_onscreen_buffers(present_fence, release_fences);
    update_client_target(target, present_fence);

    /* What GL composition does when it binds a Wayland client's buffer:
     * the client may draw its next frame. */
    for (size_t k = 0; k < renderables; k++)
    {
        if (frame_types[k] != HWC2_COMPOSITION_DEVICE)
            continue;
        if (auto const wayland = std::dynamic_pointer_cast<WaylandNativeBuffer>(native_buffer_of(frame_buffers[k])))
            wayland->consumed();
    }
    return present_fence;
}

void mga::Hwc2DisplayComposition::release_onscreen_buffers(int present_fence, std::vector<int>& release_fences)
{
    for (size_t k = 0; k < layers.size(); k++)
    {
        auto& layer = layers[k];
        bool const device = k < frame_types.size() && frame_types[k] == HWC2_COMPOSITION_DEVICE;
        auto const current = device ? frame_buffers[k] : nullptr;
        auto& release_fence = release_fences[k];

        if (layer.onscreen && !same_buffer(layer.onscreen, current))
        {
            /* The device stops reading it when the layer's release fence
             * signals or, without one, when this frame is on screen. */
            auto const fence = release_fence >= 0 ? release_fence : dup_fence(present_fence);
            release_fence = -1;
            guard(layer.onscreen, fence);
        }
        if (release_fence >= 0)
        {
            close(release_fence);
            release_fence = -1;
        }
        layer.onscreen = current;
        layer.latched = current;
    }

    for (auto const& buffer : retired)
        guard(buffer, dup_fence(present_fence));
    retired.clear();
}

void mga::Hwc2DisplayComposition::update_client_target(
    std::shared_ptr<mg::Buffer> const& target, int present_fence)
{
    /* HWC2 present fences signal when this frame is on screen, so when the
     * previous client target is no longer read. */
    if (onscreen_client_target)
        guard(onscreen_client_target, dup_fence(present_fence));
    onscreen_client_target = target;
}

void mga::Hwc2DisplayComposition::device_failure(char const* what, hwc2_error_t error)
{
    consecutive_failures++;
    if (failures_logged < max_failures_logged)
    {
        failures_logged++;
        mir::log_warning("HWC2 device composition: %s failed (%s); composing this frame with GL",
            what, error_name(error));
    }
    if (device_composition_on && consecutive_failures >= max_consecutive_failures)
    {
        device_composition_on = false;
        mir::log_warning("HWC2 device composition: off after %u failed frames in a row; "
            "composing everything with GL", consecutive_failures);
    }
}
