/*
 * Copyright © 2014 Canonical Ltd.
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
 *
 * Authored by: Kevin DuBois <kevin.dubois@canonical.com>
 */

#include "mir/graphics/frame.h"
#include "real_hwc2_wrapper.h"
#include "hwc_layerlist.h"
#include "swapping_gl_context.h"
#include "native_buffer.h"
#include "buffer.h"
#include "hwc_report.h"
#include "display_device_exceptions.h"
#include <boost/throw_exception.hpp>
#include <stdexcept>
#include <sstream>
#include <algorithm>
#include <sync/sync.h>
#include <deviceinfo/deviceinfo.h>

#define MIR_LOG_COMPONENT "android/server"
#include "mir/log.h"

namespace mg = mir::graphics;
namespace mga=mir::graphics::android;

namespace
{

static inline const char* getErrorName(hwc2_error_t error) {
    switch (error) {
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

mga::DisplayName display_name(int raw_name)
{
    switch(raw_name)
    {
        default:
        case HWC_DISPLAY_PRIMARY:
            return mga::DisplayName::primary;
        case HWC_DISPLAY_EXTERNAL:
            return mga::DisplayName::external;
        case HWC_DISPLAY_VIRTUAL:
            return mga::DisplayName::virt;
    }
}

//note: The destruction ordering of RealHwc2Wrapper should be enough to ensure that the
//callbacks are not called after the hwc module is closed. However, some badly synchronized
//drivers continue to call the hooks for a short period after we call close(). (LP: 1364637)
static std::mutex callback_lock;

static void refresh_hook(HWC2EventListener* listener, int32_t sequenceId, hwc2_display_t display)
{
    mga::Hwc2Callbacks const* callbacks{nullptr};
    if ((callbacks = reinterpret_cast<mga::Hwc2Callbacks const*>(listener)) && callbacks->self)
    {
        std::unique_lock<std::mutex> lk(callback_lock);
        callbacks->self->invalidate();
    }
}

static void vsync_hook(HWC2EventListener* listener, int32_t sequenceId, hwc2_display_t display,
    int64_t timestamp)
{
    mga::Hwc2Callbacks const* callbacks{nullptr};
    if ((callbacks = reinterpret_cast<mga::Hwc2Callbacks const*>(listener)) && callbacks->self)
    {
        std::unique_lock<std::mutex> lk(callback_lock);
        // hwcomposer.h says the clock used is CLOCK_MONOTONIC, and testing
        // on various devices confirms this is the case...
        mg::Frame::Timestamp hwc_time{CLOCK_MONOTONIC,
                                      std::chrono::nanoseconds{timestamp}};
        callbacks->self->vsync(display_name(display), hwc_time);
    }
}

static void hotplug_hook(HWC2EventListener* listener, int32_t sequenceId,
    hwc2_display_t display, bool connected, bool primaryDisplay)
{
    mga::Hwc2Callbacks const* callbacks{nullptr};
    std::unique_lock<std::mutex> lk(callback_lock);

    mir::log_info("hotplug_hook(%d, %" PRIu64 ", %s, %s)",
           sequenceId, display,
           connected ? "connected" : "disconnected",
           primaryDisplay ? "primary" : "external");

    if ((callbacks = reinterpret_cast<mga::Hwc2Callbacks const*>(listener)) && callbacks->self)
        callbacks->self->hotplug(display, connected, primaryDisplay);
}
static mga::Hwc2Callbacks hwc_callbacks{{vsync_hook, hotplug_hook, refresh_hook}, nullptr, nullptr};

static mga::HWC2DisplayConfig_ptr get_active_config(
    hwc2_compat_device_t* hwc2_device,
    std::unordered_map<int, mga::hwc2_compat_display_ptr> const &hwc2_displays,
    mga::DisplayName display_name)
{
    auto &hwc2_display = hwc2_displays[as_hwc_display(display_name)];
    if (!hwc2_display) {
        std::stringstream ss;
        ss << "Attempted to get active configuration for unconnected display: " << as_hwc_display(display_name);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }

    return mga::HWC2DisplayConfig_ptr(
        hwc2_compat_display_get_active_config(hwc2_display.get()));
}

static bool has_backpressure_property_enabled()
{
    DeviceInfo device_info;
    auto const backpressure_val = device_info.get("MirAndroidPlatformServerBackpressure", "false");
    return (backpressure_val == "true" || backpressure_val == "1" || backpressure_val == "yes");
}

static bool flip_width_and_height_enabled()
{
    DeviceInfo device_info;
    auto const flip_val = device_info.get("MirAndroidPlatformServerFlipWidthAndHeight", "false");
    return (flip_val == "true" || flip_val == "1" || flip_val == "yes");
}
}

int mga::RealHwc2Wrapper::composerSequenceId = 0;

mga::RealHwc2Wrapper::RealHwc2Wrapper(
    std::shared_ptr<mga::HwcReport> const& report) :
    report(report),
    avoid_backpressure(!has_backpressure_property_enabled()),
    flip_width_and_height(flip_width_and_height_enabled()),
    device_api(mga::make_hybris_hwc2_device_api()),
    /* Mir's positions are not in the device's coordinates when they are flipped. */
    device_composition(mga::hwc2_device_composition_requested() && !flip_width_and_height)
{
    mir::log_info("HWC2 device composition (overlay planes): %s", device_composition ? "on" : "off");

    std::unique_lock<std::mutex> lk(callback_lock);

    hwc2_device = hwc2_compat_device_new(false);
    assert(hwc2_device);
    // hwc_device->registerProcs(hwc_device.get(), reinterpret_cast<hwc_procs_t*>(&hwc_callbacks));

    is_plugged[HWC_DISPLAY_PRIMARY].store(false);
    is_plugged[HWC_DISPLAY_EXTERNAL].store(false);
    is_plugged[HWC_DISPLAY_VIRTUAL].store(true);

    hwc_callbacks.self = this;
    hwc_callbacks.hwc2_device = hwc2_device;

    lk.unlock();
    hwc2_compat_device_register_callback(hwc2_device, reinterpret_cast<HWC2EventListener*>(&hwc_callbacks),
        mga::RealHwc2Wrapper::composerSequenceId++);
    lk.lock();
}

mga::RealHwc2Wrapper::~RealHwc2Wrapper()
{
    std::unique_lock<std::mutex> lk(callback_lock);
    hwc_callbacks.self = nullptr;
}

void mga::RealHwc2Wrapper::prepare(
    std::list<DisplayContents> const& contents) const
{
    std::lock_guard<std::mutex> lock{composition_lock};
    for (auto const& content : contents)
    {
        auto const display_id = as_hwc_display(content.name);
        if (!active_displays[display_id])
            continue;
        // only primary and external for now
        if (display_id != HWC_DISPLAY_PRIMARY && display_id != HWC_DISPLAY_EXTERNAL)
            continue;

        auto& composition = compositions[display_id];
        if (!composition)
        {
            composition = std::make_unique<mga::Hwc2DisplayComposition>(
                device_api, hwc2_displays[display_id].get(), device_composition);
        }
        composition->prepare(content.list, content.context.last_rendered_buffer()->size());
    }
}

void mga::RealHwc2Wrapper::set(
    std::list<DisplayContents> const& contents) const
{
    std::lock_guard<std::mutex> lock{composition_lock};
    for (auto const& content : contents)
    {
        auto const display_id = as_hwc_display(content.name);
        if (!active_displays[display_id])
            continue;
        if (display_id != HWC_DISPLAY_PRIMARY && display_id != HWC_DISPLAY_EXTERNAL)
            continue;

        auto const composition = compositions.find(display_id);
        if (composition == compositions.end())
            continue;

        // HWC2 present fences signal when the frame n is displayed on screen
        // and the buffers of the previous frame n-1 are no longer needed.

        // See https://android.googlesource.com/platform/hardware/interfaces/+/refs/heads/
        // android11-gsi/graphics/composer/2.1/utils/hwc2on1adapter/include/hwc2on1adapter/HWC2On1Adapter.h#137
        // and https://source.android.com/docs/core/graphics/sync#hardware_composer_integration
        int const present_fence = composition->second->present(content.list);

        // Wait for the previously submitted frame to be displayed to ensure we're not rendering too fast
        // FIXME: is needed at all?
        auto& previous_present_fence = last_present_fence[display_id];
        if (previous_present_fence != -1)
        {
            sync_wait(previous_present_fence, -1);
            close(previous_present_fence);
            previous_present_fence = -1;
        }
        if (present_fence >= 0)
            previous_present_fence = present_fence;
    }
}

void mga::RealHwc2Wrapper::vsync_signal_on(DisplayName display_name) const
{
    auto hwc2_display = hwc2_displays[as_hwc_display(display_name)].get();
    hwc2_compat_display_set_vsync_enabled(hwc2_display, HWC2_VSYNC_ENABLE);
    report->report_vsync_on();
}

void mga::RealHwc2Wrapper::vsync_signal_off(DisplayName display_name) const
{
    auto hwc2_display = hwc2_displays[as_hwc_display(display_name)].get();
    hwc2_compat_display_set_vsync_enabled(hwc2_display, HWC2_VSYNC_DISABLE);
    report->report_vsync_off();
}

void mga::RealHwc2Wrapper::display_on(DisplayName display_name) const
{
    BOOST_THROW_EXCEPTION(std::runtime_error("display_on() should not be used with HWC2 platform"));
}

void mga::RealHwc2Wrapper::display_off(DisplayName display_name) const
{
    BOOST_THROW_EXCEPTION(std::runtime_error("display_off() should not be used with HWC2 platform"));
    report->report_display_off();
}

void mga::RealHwc2Wrapper::subscribe_to_events(
        void const* subscriber,
        std::function<void(DisplayName, mg::Frame::Timestamp)> const& vsync,
        std::function<void(DisplayName, bool)> const& hotplug,
        std::function<void()> const& invalidate)
{
    std::unique_lock<std::mutex> lk(callback_map_lock);
    callback_map[subscriber] = {vsync, hotplug, invalidate};
}

void mga::RealHwc2Wrapper::unsubscribe_from_events(void const* subscriber) noexcept
{
    std::unique_lock<std::mutex> lk(callback_map_lock);
    auto it = callback_map.find(subscriber);
    if (it != callback_map.end())
        callback_map.erase(it);
}

void mga::RealHwc2Wrapper::vsync(DisplayName name, mg::Frame::Timestamp timestamp) noexcept
{
    std::unique_lock<std::mutex> lk(callback_map_lock);
    for(auto const& callbacks : callback_map)
    {
        try
        {
            callbacks.second.vsync(name, timestamp);
        }
        catch (...)
        {
        }
    }
}

void mga::RealHwc2Wrapper::hotplug(hwc2_display_t disp, bool connected, bool primaryDisplay) noexcept
{
    // Make sure to register the hotplug before triggering updates
    hwc2_compat_device_on_hotplug(hwc2_device, disp, connected);

    int display_id = primaryDisplay ? HWC_DISPLAY_PRIMARY : HWC_DISPLAY_EXTERNAL;

    if (connected) {
        if (auto new_display = hwc2_compat_device_get_display_by_id(hwc2_device, disp)) {
            mir::log_warning("hotplug: Adding display %" PRIu64 " with id %i", disp, display_id);

            // Check if this is the same display
            auto &oldDisplay = hwc2_displays[display_id];
            if (oldDisplay) {
                mir::log_warning("hotplug: We have an old display with this id, replacing this!");
            }
            {
                // its layers belong to the old display
                std::lock_guard<std::mutex> lock{composition_lock};
                compositions.erase(display_id);
            }

            hwc2_display_delete deleter;
            deleter.hwc2_device = hwc2_device;

            hwc2_displays[display_id] = hwc2_compat_display_ptr(new_display, deleter);
            last_present_fence[display_id] = -1;
            active_displays[display_id] = true;
        } else {
            mir::log_warning("hotplug: Something went wrong when trying to get display id!");
        }
    } else {
        auto &oldDisplay = hwc2_displays[display_id];
        if (!oldDisplay) {
            mir::log_warning("hotplug: Could not find display to remove, ignoring");
        } else {
            mir::log_info("hotplug: Removing display %i", display_id);
            {
                std::lock_guard<std::mutex> lock{composition_lock};
                compositions.erase(display_id);
            }
            hwc2_displays[display_id] = nullptr;
            active_displays[display_id] = false;
        }
    }

    is_plugged[display_id].store(connected);

    auto name = display_name(disp);
    std::unique_lock<std::mutex> lk(callback_map_lock);
    for(auto const& callbacks : callback_map)
    {
        try
        {
            callbacks.second.hotplug(name, connected);
        }
        catch (...)
        {
        }
    }
}

void mga::RealHwc2Wrapper::invalidate() noexcept
{
    std::unique_lock<std::mutex> lk(callback_map_lock);

    // Depending on the device and its drivers it might be beneficial
    // to either overcommit/backpressure or not.
    bool missed_a_frame{false};

    for (auto& display : hwc2_displays) {
        const int display_id = display.first;
        int _last_present_fence = last_present_fence[display_id];
        if (_last_present_fence < 0)
            continue;

        struct sync_fence_info_data* fence_info = sync_fence_info(_last_present_fence);
        const bool frameMissed = (fence_info && fence_info->status != 1);
        if (fence_info)
            sync_fence_info_free(fence_info);

        // Wait a short grace period before continuing
        if (frameMissed) {
            sync_wait(_last_present_fence, 1);
        }
        close(_last_present_fence);
        last_present_fence[display_id] = -1;
        missed_a_frame |= frameMissed;
    }

    // Ok, we missed a frame on a screen..
    // - Now, either ignore and don't cause backpressure to happen
    // - Explicitly cause backpressure to happen

    // Case one: avoid backpressure
    if (missed_a_frame && avoid_backpressure)
        return;

    // Case two: run invalidation callbacks anyway
    for(auto const& callbacks : callback_map)
    {
        try
        {
            callbacks.second.invalidate();
        }
        catch (...)
        {
        }
    }
}

std::vector<mga::ConfigId> mga::RealHwc2Wrapper::display_configs(DisplayName display_name) const
{
    //Check first if display is unplugged, as some hw composers incorrectly report display configurations
    //when they have already triggered an unplug event.
    if (!is_plugged[mga::as_hwc_display(display_name)].load())
        return {};

    // //No way to get the number of display configs. SF uses 128 possible spots, but that seems excessive.
    // static size_t const max_configs = 16;
    // size_t num_configs = max_configs;
    // static uint32_t display_config[max_configs] = {};
    // if (hwc_device->getDisplayConfigs(hwc_device.get(), as_hwc_display(display_name), display_config, &num_configs))
    //     return {};

    // auto i = 0u;
    // std::vector<mga::ConfigId> config_ids{std::min(max_configs, num_configs)};
    // for(auto& id : config_ids)
    //     id = mga::ConfigId{display_config[i++]};
    // return config_ids;
    return {active_config_for(display_name)};
}

int mga::RealHwc2Wrapper::display_attributes(
    DisplayName display_name, ConfigId config_id, uint32_t const* attributes, int32_t* values) const
{
    auto config = get_active_config(hwc2_device, hwc2_displays, display_name);
    if (!config) {
        std::stringstream ss;
        ss << "No active configuration for display: " << as_hwc_display(display_name);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }

    for (int i = 0; attributes[i] != HWC_DISPLAY_NO_ATTRIBUTE; i++) {
        switch(attributes[i]) {
            case HWC_DISPLAY_WIDTH:
                values[i] = !flip_width_and_height ? config->width : config->height;
                break;
            case HWC_DISPLAY_HEIGHT:
                values[i] = !flip_width_and_height ? config->height : config->width;
                break;
            case HWC_DISPLAY_VSYNC_PERIOD:
                values[i] = config->vsyncPeriod;
                break;
            case HWC_DISPLAY_DPI_X:
                values[i] = config->dpiX * 1000;
                break;
            case HWC_DISPLAY_DPI_Y:
                values[i] = config->dpiY * 1000;
                break;
        }
    }
    return 0;
}

void mga::RealHwc2Wrapper::power_mode(DisplayName display_name, PowerMode mode) const
{
    if (display_name == mga::DisplayName::primary || display_name == mga::DisplayName::external) {
        auto hwc2_display = hwc2_displays[mga::as_hwc_display(display_name)].get();
        auto hwc2_mode = HWC2_POWER_MODE_ON;

        switch (mode) {
            case PowerMode::off:
                hwc2_mode = HWC2_POWER_MODE_OFF;
                break;
            case PowerMode::doze:
                hwc2_mode = HWC2_POWER_MODE_DOZE;
                break;
            case PowerMode::doze_suspend:
                hwc2_mode = HWC2_POWER_MODE_DOZE_SUSPEND;
                break;
        }

        if (auto error = hwc2_compat_display_set_power_mode(hwc2_display, hwc2_mode)) {
            mir::log_warning("error during hwc set(). rc = %d", static_cast<int>(error));
        }
    }
    report->report_power_mode(mode);
}

bool mga::RealHwc2Wrapper::has_active_config(DisplayName display_name) const
{
    auto config = get_active_config(hwc2_device, hwc2_displays, display_name);
    return config.get() != nullptr;
}

mga::ConfigId mga::RealHwc2Wrapper::active_config_for(DisplayName display_name) const
{
    auto config = get_active_config(hwc2_device, hwc2_displays, display_name);
    if (!config)
    {
        std::stringstream ss;
        ss << "No active configuration for display: " << as_hwc_display(display_name);
        BOOST_THROW_EXCEPTION(std::runtime_error(ss.str()));
    }
    return mga::ConfigId{static_cast<uint32_t>(config->id)};
}

void mga::RealHwc2Wrapper::set_active_config(DisplayName display_name, ConfigId id) const
{
    int rc = 0;
    //int rc = hwc_device->setActiveConfig(hwc_device.get(), as_hwc_display(display_name), id.as_value());
    if (rc < 0)
        BOOST_THROW_EXCEPTION(std::system_error(rc, std::system_category(), "unable to set active display config"));
}

bool mga::RealHwc2Wrapper::display_connected(DisplayName display_name) const
{
    size_t num_configs = 0;
    //return hwc_device->getDisplayConfigs(hwc_device.get(), as_hwc_display(display_name), nullptr, &num_configs) == 0;
    return is_plugged[as_hwc_display(display_name)].load();
}

