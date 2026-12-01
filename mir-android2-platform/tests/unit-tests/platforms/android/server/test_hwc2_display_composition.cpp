/*
 * Copyright © 2026 lexia lim
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "src/platforms/android/server/hwc2_display_composition.h"
#include "src/platforms/android/server/hwc_layerlist.h"
#include "src/platforms/android/server/wayland_native_buffer.h"
#include "mir/test/doubles/stub_renderable.h"
#include "mir/test/doubles/stub_buffer.h"
#include "mir/test/doubles/mock_android_native_buffer.h"
#include "mir/fd.h"

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <deque>
#include <fcntl.h>
#include <map>
#include <set>
#include <cstdlib>
#include <unistd.h>

namespace mg = mir::graphics;
namespace mga = mir::graphics::android;
namespace mtd = mir::test::doubles;
namespace geom = mir::geometry;
using namespace testing;

namespace
{
int new_fence()
{
    return open("/dev/null", O_RDONLY | O_CLOEXEC);
}

bool valid_fd(int fd)
{
    return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

/*
 * An HWC2 device that keeps to the protocol: present needs a validation
 * after the last change of state other than a buffer, and an accepted one
 * if the validation changed anything. It composes at most max_device_layers
 * device layers, the lowest first, and gives the rest back to the client.
 */
struct FakeHwc2Device : mga::Hwc2DeviceApi
{
    struct Layer
    {
        int32_t type{HWC2_COMPOSITION_INVALID};
        int32_t blend{HWC2_BLEND_MODE_INVALID};
        int32_t frame[4]{};
        int32_t visible[4]{};
        float crop[4]{};
        float alpha{-1.0f};
        int32_t transform{-1};
        int64_t z{-1};
        ANativeWindowBuffer* buffer{nullptr};
        int buffer_sets{0};
        int fences{0};
    };

    std::map<hwc2_compat_layer_t*, Layer> layers;
    uintptr_t next_layer{0x1000};

    bool z_order{true};
    bool changed_types{true};
    size_t max_device_layers{8};
    bool fail_create{false};
    hwc2_error_t validate_error{HWC2_ERROR_NONE};
    /* the next this many validations fail with validate_error */
    int validate_failures{0};
    std::deque<hwc2_error_t> present_errors;
    bool release_fences_given{true};

    bool validated{false};
    bool needs_accept{false};
    std::map<hwc2_compat_layer_t*, int32_t> changes;

    int validates{0};
    int accepts{0};
    int presents{0};
    int presented_frames{0};
    int client_target_sets{0};
    int presents_missing_client_target{0};
    ANativeWindowBuffer* client_target{nullptr};
    bool client_target_set_since_validate{false};
    bool client_target_had_fence{false};

    std::map<hwc2_compat_layer_t*, ANativeWindowBuffer*> shown;
    std::set<hwc2_compat_layer_t*> replaced;

    ~FakeHwc2Device()
    {
        EXPECT_THAT(layers.size(), Eq(0u)) << "layers left behind";
    }

    void changed() { validated = false; }

    hwc2_compat_layer_t* create_layer(hwc2_compat_display_t*) override
    {
        if (fail_create)
            return nullptr;
        auto const layer = reinterpret_cast<hwc2_compat_layer_t*>(next_layer += 0x10);
        layers[layer] = {};
        changed();
        return layer;
    }
    void destroy_layer(hwc2_compat_display_t*, hwc2_compat_layer_t* layer) override
    {
        EXPECT_THAT(layers.count(layer), Eq(1u));
        layers.erase(layer);
        shown.erase(layer);
        changed();
    }
    hwc2_error_t set_composition_type(hwc2_compat_layer_t* l, int32_t type) override
    {
        layers.at(l).type = type; changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_blend_mode(hwc2_compat_layer_t* l, int32_t mode) override
    {
        layers.at(l).blend = mode; changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_buffer(hwc2_compat_layer_t* l, ANativeWindowBuffer* buffer, int fence) override
    {
        auto& layer = layers.at(l);
        layer.buffer = buffer;
        layer.buffer_sets++;
        if (fence >= 0)
        {
            EXPECT_TRUE(valid_fd(fence));
            layer.fences++;
            close(fence);
        }
        return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_source_crop(hwc2_compat_layer_t* l, float a, float b, float c, float d) override
    {
        auto& crop = layers.at(l).crop; crop[0] = a; crop[1] = b; crop[2] = c; crop[3] = d;
        changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_display_frame(hwc2_compat_layer_t* l, int32_t a, int32_t b, int32_t c, int32_t d) override
    {
        auto& frame = layers.at(l).frame; frame[0] = a; frame[1] = b; frame[2] = c; frame[3] = d;
        changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_visible_region(hwc2_compat_layer_t* l, int32_t a, int32_t b, int32_t c, int32_t d) override
    {
        auto& visible = layers.at(l).visible; visible[0] = a; visible[1] = b; visible[2] = c; visible[3] = d;
        changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_plane_alpha(hwc2_compat_layer_t* l, float alpha) override
    {
        layers.at(l).alpha = alpha; changed(); return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_transform(hwc2_compat_layer_t* l, int32_t transform) override
    {
        layers.at(l).transform = transform; changed(); return HWC2_ERROR_NONE;
    }
    bool can_set_z_order() const override { return z_order; }
    hwc2_error_t set_z_order(hwc2_compat_layer_t* l, uint32_t z) override
    {
        EXPECT_TRUE(z_order) << "z-order set without support";
        layers.at(l).z = z; changed(); return HWC2_ERROR_NONE;
    }
    bool can_get_changed_composition_types() const override { return changed_types; }
    hwc2_error_t get_changed_composition_types(
        hwc2_compat_display_t*,
        std::vector<hwc2_compat_layer_t*> const& asked,
        std::vector<int32_t>& types) override
    {
        EXPECT_TRUE(changed_types) << "changed types read without support";
        types.assign(asked.size(), HWC2_COMPOSITION_INVALID);
        for (size_t i = 0; i < asked.size(); i++)
        {
            auto const it = changes.find(asked[i]);
            if (it != changes.end())
                types[i] = it->second;
        }
        return HWC2_ERROR_NONE;
    }
    hwc2_error_t validate(hwc2_compat_display_t*, uint32_t* num_types, uint32_t* num_requests) override
    {
        validates++;
        *num_types = 0;
        *num_requests = 0;
        if (validate_failures > 0)
        {
            validate_failures--;
            return validate_error;
        }

        changes.clear();
        std::vector<std::pair<int64_t, hwc2_compat_layer_t*>> device;
        for (auto const& layer : layers)
        {
            if (layer.second.type != HWC2_COMPOSITION_DEVICE)
                continue;
            if (!layer.second.buffer)
                changes[layer.first] = HWC2_COMPOSITION_CLIENT;
            else
                device.emplace_back(layer.second.z, layer.first);
        }
        std::sort(device.begin(), device.end());
        for (size_t i = max_device_layers; i < device.size(); i++)
            changes[device[i].second] = HWC2_COMPOSITION_CLIENT;

        *num_types = changes.size();
        validated = true;
        needs_accept = !changes.empty();
        client_target_set_since_validate = false;
        return changes.empty() ? HWC2_ERROR_NONE : HWC2_ERROR_HAS_CHANGES;
    }
    hwc2_error_t accept_changes(hwc2_compat_display_t*) override
    {
        accepts++;
        for (auto const& change : changes)
            layers.at(change.first).type = change.second;
        changes.clear();
        needs_accept = false;
        return HWC2_ERROR_NONE;
    }
    hwc2_error_t set_client_target(hwc2_compat_display_t*, ANativeWindowBuffer* buffer, int fence) override
    {
        client_target_sets++;
        client_target = buffer;
        client_target_set_since_validate = true;
        client_target_had_fence = fence >= 0;
        if (fence >= 0)
        {
            EXPECT_TRUE(valid_fd(fence));
            close(fence);
        }
        return HWC2_ERROR_NONE;
    }
    hwc2_error_t present(hwc2_compat_display_t*, int* fence) override
    {
        presents++;
        *fence = -1;
        if (!present_errors.empty())
        {
            auto const error = present_errors.front();
            present_errors.pop_front();
            if (error != HWC2_ERROR_NONE)
                return error;
        }
        if (!validated || needs_accept)
            return HWC2_ERROR_NOT_VALIDATED;

        bool any_client{false};
        replaced.clear();
        for (auto const& layer : layers)
        {
            if (layer.second.type == HWC2_COMPOSITION_DEVICE)
            {
                auto& on = shown[layer.first];
                if (on && on != layer.second.buffer)
                    replaced.insert(layer.first);
                on = layer.second.buffer;
            }
            else
            {
                any_client = true;
                shown.erase(layer.first);
            }
        }
        if (any_client && !client_target)
            presents_missing_client_target++;
        presented_frames++;
        *fence = new_fence();
        return HWC2_ERROR_NONE;
    }
    hwc2_error_t release_fences(
        hwc2_compat_display_t*,
        std::vector<hwc2_compat_layer_t*> const& asked,
        std::vector<int>& fences) override
    {
        fences.assign(asked.size(), -1);
        if (!release_fences_given)
            return HWC2_ERROR_NONE;
        for (size_t i = 0; i < asked.size(); i++)
            if (replaced.count(asked[i]))
                fences[i] = new_fence();
        return HWC2_ERROR_NONE;
    }

    std::vector<Layer> by_creation() const
    {
        std::vector<Layer> result;
        for (auto const& layer : layers)
            result.push_back(layer.second);
        return result;
    }
};

struct TestBuffer
{
    explicit TestBuffer(geom::Size size) :
        native{std::make_shared<NiceMock<mtd::MockAndroidNativeBuffer>>(size)},
        buffer{std::make_shared<mtd::StubBuffer>(native, size)}
    {
    }

    /* Each copy_fence() hands out a new fence fd, as a buffer the client
     * still renders to does. */
    void with_render_fences()
    {
        ON_CALL(*native, copy_fence()).WillByDefault(Invoke([] { return new_fence(); }));
    }

    std::shared_ptr<NiceMock<mtd::MockAndroidNativeBuffer>> native;
    std::shared_ptr<mtd::StubBuffer> buffer;
};

struct Hwc2DisplayComposition : Test
{
    Hwc2DisplayComposition()
    {
        auto const display_ptr = reinterpret_cast<hwc2_compat_display_t*>(0x42);
        display = display_ptr;
    }

    std::shared_ptr<FakeHwc2Device> const device{std::make_shared<FakeHwc2Device>()};
    hwc2_compat_display_t* display;
    geom::Size const screen{2240, 1400};
    TestBuffer fb{screen};
    TestBuffer fb2{screen};

    mg::RenderableList renderables(std::vector<std::pair<TestBuffer*, geom::Rectangle>> const& list)
    {
        mg::RenderableList result;
        for (auto const& item : list)
            result.push_back(std::make_shared<mtd::StubRenderable>(item.first->buffer, item.second));
        return result;
    }

    std::unique_ptr<mga::LayerList> layer_list(mg::RenderableList const& list)
    {
        return std::make_unique<mga::LayerList>(std::make_shared<mga::FloatSourceCrop>(), list, geom::Displacement{});
    }

    /* One frame as HwcDevice::commit drives it: prepare, render the client
     * layers into the framebuffer target, the overlays' acquire fences
     * (each frame: the tests do not repeat on-screen buffers), set, release. */
    int frame(mga::Hwc2DisplayComposition& composition, mga::LayerList& list, TestBuffer& target)
    {
        composition.prepare(list, screen);
        if (list.needs_swapbuffers())
        {
            list.setup_fb(target.buffer);
            list.swap_occurred();
        }
        for (auto& entry : list)
            if (entry.layer.is_overlay() && entry.layer.buffer())
                entry.layer.set_acquirefence();
        int const present_fence = composition.present(list);
        for (auto& entry : list)
            entry.layer.release_buffer();
        mir::Fd retire_fence{list.retirement_fence()};
        return present_fence;
    }

    void close_fence(int fence)
    {
        if (fence >= 0)
            close(fence);
    }
};
}

TEST_F(Hwc2DisplayComposition, a_single_renderable_goes_to_the_device)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    composition.prepare(*list, screen);

    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_OVERLAY));
    ASSERT_THAT(device->layers.size(), Eq(1u));
    auto const layer = device->by_creation()[0];
    EXPECT_THAT(layer.type, Eq(HWC2_COMPOSITION_DEVICE));
    EXPECT_THAT(layer.buffer, Eq(surface.native->anwb()));
    EXPECT_THAT(layer.blend, Eq(HWC2_BLEND_MODE_NONE));
    EXPECT_THAT(layer.frame, ElementsAre(0, 0, 2240, 1400));
    EXPECT_THAT(layer.visible, ElementsAre(0, 0, 2240, 1400));
    EXPECT_THAT(layer.crop, ElementsAre(0.0f, 0.0f, 2240.0f, 1400.0f));
    EXPECT_THAT(layer.alpha, FloatEq(1.0f));
    EXPECT_THAT(layer.transform, Eq(0));
    EXPECT_THAT(layer.z, Eq(0));

    int const present_fence = composition.present(*list);
    for (auto& entry : *list)
        entry.layer.release_buffer();

    EXPECT_THAT(device->presented_frames, Eq(1));
    EXPECT_THAT(device->client_target_sets, Eq(0));
    EXPECT_TRUE(valid_fd(present_fence));
    close_fence(present_fence);
}

TEST_F(Hwc2DisplayComposition, a_device_only_frame_renders_nothing_with_gl)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    close_fence(frame(composition, *list, fb));
    /* the second frame of the same list: the framebuffer target is no longer
     * new, so HwcDevice has nothing to render */
    TestBuffer next{screen};
    list->update_list(renderables({{&next, {{0, 0}, screen}}}), {});
    composition.prepare(*list, screen);

    EXPECT_FALSE(list->needs_swapbuffers());
    EXPECT_THAT(list->rejected_renderables().size(), Eq(0u));
    close_fence(composition.present(*list));
    for (auto& entry : *list)
        entry.layer.release_buffer();
    EXPECT_THAT(device->presents_missing_client_target, Eq(0));
}

TEST_F(Hwc2DisplayComposition, without_renderables_one_client_layer_shows_the_client_target)
{
    auto list = layer_list({});
    mga::Hwc2DisplayComposition composition{device, display, true};

    int const present_fence = frame(composition, *list, fb);

    ASSERT_THAT(device->layers.size(), Eq(1u));
    auto const layer = device->by_creation()[0];
    EXPECT_THAT(layer.type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(layer.frame, ElementsAre(0, 0, 2240, 1400));
    EXPECT_THAT(layer.blend, Eq(HWC2_BLEND_MODE_NONE));
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
    EXPECT_THAT(device->presented_frames, Eq(1));
    close_fence(present_fence);
}

TEST_F(Hwc2DisplayComposition, with_device_composition_off_the_client_composes_the_renderables)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, false};

    composition.prepare(*list, screen);

    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_FRAMEBUFFER));
    ASSERT_THAT(device->layers.size(), Eq(1u));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(device->by_creation()[0].buffer, IsNull());

    list->setup_fb(fb.buffer);
    list->swap_occurred();
    close_fence(composition.present(*list));
    for (auto& entry : *list)
        entry.layer.release_buffer();
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
}

TEST_F(Hwc2DisplayComposition, the_client_target_gets_its_own_acquire_fence)
{
    /* Two renderables, composed by the client: the framebuffer target is the
     * third entry, not the second. */
    fb.with_render_fences();
    TestBuffer a{screen}, b{screen};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{0, 0}, {100, 100}}}}));
    mga::Hwc2DisplayComposition composition{device, display, false};

    close_fence(frame(composition, *list, fb));

    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
    EXPECT_TRUE(device->client_target_had_fence);
}

TEST_F(Hwc2DisplayComposition, several_renderables_need_z_order)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    device->z_order = false;
    mga::Hwc2DisplayComposition composition{device, display, true};

    composition.prepare(*list, screen);

    EXPECT_THAT(device->layers.size(), Eq(1u));
    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_FRAMEBUFFER));
    EXPECT_THAT(list->native_list()->hwLayers[1].compositionType, Eq(HWC_FRAMEBUFFER));
    list->setup_fb(fb.buffer);
    close_fence(composition.present(*list));
}

TEST_F(Hwc2DisplayComposition, several_renderables_stack_in_list_order)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    close_fence(frame(composition, *list, fb));

    ASSERT_THAT(device->layers.size(), Eq(2u));
    auto const layers = device->by_creation();
    EXPECT_THAT(layers[0].z, Eq(0));
    EXPECT_THAT(layers[0].buffer, Eq(a.native->anwb()));
    EXPECT_THAT(layers[1].z, Eq(1));
    EXPECT_THAT(layers[1].buffer, Eq(b.native->anwb()));
    EXPECT_THAT(layers[1].frame, ElementsAre(100, 200, 740, 560));
    EXPECT_THAT(layers[1].crop, ElementsAre(0.0f, 0.0f, 640.0f, 360.0f));
    EXPECT_THAT(device->client_target_sets, Eq(0));
}

TEST_F(Hwc2DisplayComposition, a_layer_the_device_gives_back_is_rendered_into_the_client_target)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    device->max_device_layers = 1;
    mga::Hwc2DisplayComposition composition{device, display, true};

    composition.prepare(*list, screen);

    EXPECT_THAT(device->validates, Eq(1));
    EXPECT_THAT(device->accepts, Eq(1));
    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_OVERLAY));
    EXPECT_THAT(list->native_list()->hwLayers[1].compositionType, Eq(HWC_FRAMEBUFFER));
    auto const rejected = list->rejected_renderables();
    ASSERT_THAT(rejected.size(), Eq(1u));
    EXPECT_THAT(rejected.front()->buffer(), Eq(b.buffer));

    list->setup_fb(fb.buffer);
    list->swap_occurred();
    close_fence(composition.present(*list));
    for (auto& entry : *list)
        entry.layer.release_buffer();
    EXPECT_THAT(device->presented_frames, Eq(1));
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
}

TEST_F(Hwc2DisplayComposition, the_next_frame_asks_the_device_again_for_a_layer_it_gave_back)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    device->max_device_layers = 1;
    mga::Hwc2DisplayComposition composition{device, display, true};
    close_fence(frame(composition, *list, fb));

    device->max_device_layers = 2;
    TestBuffer a2{screen}, b2{{640, 360}};
    list->update_list(renderables({{&a2, {{0, 0}, screen}}, {&b2, {{100, 200}, {640, 360}}}}), {});
    composition.prepare(*list, screen);

    EXPECT_THAT(list->native_list()->hwLayers[1].compositionType, Eq(HWC_OVERLAY));
    list->setup_fb(fb2.buffer);
    close_fence(composition.present(*list));
    for (auto& entry : *list)
        entry.layer.release_buffer();
}

TEST_F(Hwc2DisplayComposition, without_changed_types_a_refusal_composes_the_whole_frame_on_the_client)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    device->max_device_layers = 1;
    device->changed_types = false;
    mga::Hwc2DisplayComposition composition{device, display, true};

    close_fence(frame(composition, *list, fb));

    EXPECT_THAT(device->validates, Eq(2));
    for (auto const& layer : device->by_creation())
        EXPECT_THAT(layer.type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
    EXPECT_THAT(device->presented_frames, Eq(1));
    EXPECT_THAT(device->presents_missing_client_target, Eq(0));
}

TEST_F(Hwc2DisplayComposition, a_buffer_without_an_android_handle_stays_on_the_client)
{
    struct NotAnAndroidBuffer : mg::NativeBuffer {};
    auto plain = std::make_shared<mtd::StubBuffer>(std::make_shared<NotAnAndroidBuffer>(), screen);
    mg::RenderableList list_of{std::make_shared<mtd::StubRenderable>(plain, geom::Rectangle{{0, 0}, screen})};
    auto list = layer_list(list_of);
    mga::Hwc2DisplayComposition composition{device, display, true};

    composition.prepare(*list, screen);

    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_FRAMEBUFFER));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    list->setup_fb(fb.buffer);
    close_fence(composition.present(*list));
}

TEST_F(Hwc2DisplayComposition, the_acquire_fence_reaches_the_device_before_present)
{
    TestBuffer surface{screen};
    surface.with_render_fences();
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    close_fence(frame(composition, *list, fb));

    auto const layer = device->by_creation()[0];
    EXPECT_THAT(layer.fences, Eq(1));
    EXPECT_THAT(layer.buffer, Eq(surface.native->anwb()));
    EXPECT_THAT(list->native_list()->hwLayers[0].acquireFenceFd, Eq(-1));
}

TEST_F(Hwc2DisplayComposition, an_unchanged_buffer_is_not_given_again)
{
    TestBuffer surface{screen};
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    close_fence(frame(composition, *list, fb));
    list->update_list(renderables({{&surface, {{0, 0}, screen}}}), {});
    close_fence(frame(composition, *list, fb));

    EXPECT_THAT(device->by_creation()[0].buffer_sets, Eq(1));
    EXPECT_THAT(device->presented_frames, Eq(2));
}

TEST_F(Hwc2DisplayComposition, a_replaced_buffer_gets_the_layers_release_fence)
{
    TestBuffer first{screen}, second{screen};
    EXPECT_CALL(*first.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*second.native, update_usage(Lt(0), _)).Times(AnyNumber());
    mga::Hwc2DisplayComposition composition{device, display, true};

    auto list = layer_list(renderables({{&first, {{0, 0}, screen}}}));
    close_fence(frame(composition, *list, fb));
    Mock::VerifyAndClearExpectations(first.native.get());

    EXPECT_CALL(*first.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*first.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    EXPECT_CALL(*second.native, update_usage(Ge(0), _)).Times(0);
    list->update_list(renderables({{&second, {{0, 0}, screen}}}), {});
    close_fence(frame(composition, *list, fb));
}

TEST_F(Hwc2DisplayComposition, without_a_release_fence_the_replaced_buffer_gets_the_present_fence)
{
    TestBuffer first{screen}, second{screen};
    device->release_fences_given = false;
    mga::Hwc2DisplayComposition composition{device, display, true};

    auto list = layer_list(renderables({{&first, {{0, 0}, screen}}}));
    close_fence(frame(composition, *list, fb));

    EXPECT_CALL(*first.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*first.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    list->update_list(renderables({{&second, {{0, 0}, screen}}}), {});
    close_fence(frame(composition, *list, fb));
}

TEST_F(Hwc2DisplayComposition, a_buffer_leaving_the_device_for_gl_gets_the_present_fence)
{
    TestBuffer surface{screen};
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    close_fence(frame(composition, *list, fb));

    EXPECT_CALL(*surface.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*surface.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    /* Mir composed the next frame with GL itself */
    list->update_list({}, {});
    close_fence(frame(composition, *list, fb2));

    EXPECT_THAT(device->layers.size(), Eq(1u));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(device->client_target, Eq(fb2.native->anwb()));
}

TEST_F(Hwc2DisplayComposition, a_destroyed_layers_buffer_gets_the_present_fence)
{
    TestBuffer a{screen}, b{{640, 360}};
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}));
    close_fence(frame(composition, *list, fb));

    EXPECT_CALL(*b.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*b.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    list->update_list(renderables({{&a, {{0, 0}, screen}}}), {});
    close_fence(frame(composition, *list, fb));

    EXPECT_THAT(device->layers.size(), Eq(1u));
}

TEST_F(Hwc2DisplayComposition, the_previous_client_target_gets_the_present_fence)
{
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list({});
    close_fence(frame(composition, *list, fb));

    EXPECT_CALL(*fb.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*fb.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    list->update_list({}, {});
    close_fence(frame(composition, *list, fb2));
}

TEST_F(Hwc2DisplayComposition, a_failed_validation_falls_back_to_the_client)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    device->validate_error = HWC2_ERROR_NO_RESOURCES;
    device->validate_failures = 1;
    close_fence(frame(composition, *list, fb));

    /* the device frame's, the client-only frame's, and the one before
     * presenting a client-only frame, as before */
    EXPECT_THAT(device->validates, Eq(3));
    EXPECT_THAT(device->layers.size(), Eq(1u));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
    EXPECT_THAT(device->presented_frames, Eq(1));
    EXPECT_TRUE(composition.device_composition());
}

TEST_F(Hwc2DisplayComposition, three_failed_validations_in_a_row_switch_device_composition_off)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    device->validate_error = HWC2_ERROR_NO_RESOURCES;
    for (int i = 0; i < 3; i++)
    {
        if (i > 0)
            list->update_list(renderables({{&surface, {{0, 0}, screen}}}), {});
        device->validate_failures = 1;
        close_fence(frame(composition, *list, fb));
    }

    EXPECT_FALSE(composition.device_composition());
    EXPECT_THAT(device->presented_frames, Eq(3));
}

TEST_F(Hwc2DisplayComposition, a_failing_client_only_validation_throws_as_before)
{
    auto list = layer_list({});
    mga::Hwc2DisplayComposition composition{device, display, true};

    device->validate_error = HWC2_ERROR_BAD_DISPLAY;
    device->validate_failures = 1;
    EXPECT_THROW(composition.prepare(*list, screen), std::runtime_error);
}

TEST_F(Hwc2DisplayComposition, after_three_failed_device_frames_device_composition_is_off)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    for (int i = 0; i < 3; i++)
    {
        if (i > 0)
            list->update_list(renderables({{&surface, {{0, 0}, screen}}}), {});
        device->present_errors = {HWC2_ERROR_NO_RESOURCES};
        close_fence(frame(composition, *list, fb));
        EXPECT_THAT(composition.device_composition(), Eq(i < 2));
    }
    EXPECT_FALSE(composition.device_composition());

    TestBuffer next{screen};
    list->update_list(renderables({{&next, {{0, 0}, screen}}}), {});
    composition.prepare(*list, screen);
    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_FRAMEBUFFER));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    list->setup_fb(fb.buffer);
    close_fence(composition.present(*list));
}

TEST_F(Hwc2DisplayComposition, a_success_resets_the_failure_count)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    for (int i = 0; i < 6; i++)
    {
        if (i > 0)
            list->update_list(renderables({{&surface, {{0, 0}, screen}}}), {});
        device->present_errors = {i % 2 ? HWC2_ERROR_NONE : HWC2_ERROR_NO_RESOURCES};
        close_fence(frame(composition, *list, fb));
    }
    EXPECT_TRUE(composition.device_composition());
    EXPECT_THAT(device->presented_frames, Eq(3));
}

TEST_F(Hwc2DisplayComposition, a_failed_present_keeps_the_buffer_on_screen)
{
    TestBuffer first{screen}, second{screen};
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list(renderables({{&first, {{0, 0}, screen}}}));
    close_fence(frame(composition, *list, fb));

    EXPECT_CALL(*first.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*first.native, update_usage(Ge(0), _)).Times(0);
    device->present_errors = {HWC2_ERROR_NO_RESOURCES};
    list->update_list(renderables({{&second, {{0, 0}, screen}}}), {});
    EXPECT_THAT(frame(composition, *list, fb), Eq(-1));
    Mock::VerifyAndClearExpectations(first.native.get());

    /* the next frame gives the device the buffer again */
    auto const sets = device->by_creation()[0].buffer_sets;
    EXPECT_CALL(*first.native, update_usage(Lt(0), _)).Times(AnyNumber());
    EXPECT_CALL(*first.native, update_usage(Ge(0), mga::BufferAccess::read)).Times(1);
    list->update_list(renderables({{&second, {{0, 0}, screen}}}), {});
    close_fence(frame(composition, *list, fb));
    EXPECT_THAT(device->by_creation()[0].buffer_sets, Eq(sets + 1));
}

TEST_F(Hwc2DisplayComposition, a_present_without_validation_validates_and_presents)
{
    TestBuffer surface{screen};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};

    device->present_errors = {HWC2_ERROR_NOT_VALIDATED};
    int const present_fence = frame(composition, *list, fb);

    EXPECT_TRUE(valid_fd(present_fence));
    EXPECT_THAT(device->validates, Eq(2));
    EXPECT_THAT(device->presented_frames, Eq(1));
    EXPECT_TRUE(composition.device_composition());
    close_fence(present_fence);
}

TEST_F(Hwc2DisplayComposition, a_device_refusing_every_frame_is_left_alone_for_a_while)
{
    TestBuffer surface{screen};
    device->max_device_layers = 0;
    device->changed_types = false;
    mga::Hwc2DisplayComposition composition{device, display, true};
    auto list = layer_list(renderables({{&surface, {{0, 0}, screen}}}));

    auto next_frame = [&]
    {
        list->update_list(renderables({{&surface, {{0, 0}, screen}}}), {});
        close_fence(frame(composition, *list, fb));
    };

    close_fence(frame(composition, *list, fb));
    next_frame();
    next_frame();
    /* two validations each: the device frame's, and the whole frame's for
     * the client target */
    EXPECT_THAT(device->validates, Eq(6));

    for (int i = 0; i < 60; i++)
        next_frame();
    /* client-only frames: theirs, and the one before presenting */
    EXPECT_THAT(device->validates, Eq(6 + 120));
    EXPECT_THAT(device->layers.size(), Eq(1u));

    /* then it asks again */
    next_frame();
    EXPECT_THAT(device->validates, Eq(6 + 120 + 2));
    EXPECT_TRUE(composition.device_composition());
}

TEST_F(Hwc2DisplayComposition, a_failure_to_create_layers_falls_back_to_the_client)
{
    TestBuffer a{screen}, b{{640, 360}};
    auto list = layer_list(renderables({{&a, {{0, 0}, screen}}}));
    mga::Hwc2DisplayComposition composition{device, display, true};
    close_fence(frame(composition, *list, fb));

    device->fail_create = true;
    list->update_list(renderables({{&a, {{0, 0}, screen}}, {&b, {{100, 200}, {640, 360}}}}), {});
    close_fence(frame(composition, *list, fb));

    EXPECT_THAT(device->layers.size(), Eq(1u));
    EXPECT_THAT(device->by_creation()[0].type, Eq(HWC2_COMPOSITION_CLIENT));
    EXPECT_THAT(device->client_target, Eq(fb.native->anwb()));
}

TEST(Hwc2DeviceCompositionChoice, is_off_by_default)
{
    auto const choice = mga::choose_hwc2_device_composition(nullptr, nullptr, "/toggle", false);
    EXPECT_FALSE(choice.on);
    EXPECT_THAT(choice.reason, HasSubstr("default"));
}

TEST(Hwc2DeviceCompositionChoice, the_toggle_file_turns_it_on)
{
    auto const choice = mga::choose_hwc2_device_composition(nullptr, nullptr, "/toggle", true);
    EXPECT_TRUE(choice.on);
    EXPECT_THAT(choice.reason, HasSubstr("/toggle"));
}

TEST(Hwc2DeviceCompositionChoice, deviceinfo_overrides_the_toggle_file)
{
    EXPECT_FALSE(mga::choose_hwc2_device_composition(nullptr, "false", "/toggle", true).on);
    EXPECT_FALSE(mga::choose_hwc2_device_composition(nullptr, "0", "/toggle", true).on);
    EXPECT_TRUE(mga::choose_hwc2_device_composition(nullptr, "true", "/toggle", false).on);
    EXPECT_THAT(mga::choose_hwc2_device_composition(nullptr, "true", "/toggle", false).reason,
        HasSubstr("deviceinfo"));
}

TEST(Hwc2DeviceCompositionChoice, the_environment_overrides_everything)
{
    EXPECT_FALSE(mga::choose_hwc2_device_composition("0", "true", "/toggle", true).on);
    EXPECT_FALSE(mga::choose_hwc2_device_composition("Off", nullptr, "/toggle", true).on);
    EXPECT_FALSE(mga::choose_hwc2_device_composition("no", nullptr, "/toggle", true).on);
    EXPECT_TRUE(mga::choose_hwc2_device_composition("1", "false", "/toggle", false).on);
    EXPECT_THAT(mga::choose_hwc2_device_composition("1", "false", "/toggle", false).reason,
        HasSubstr("MIR_ANDROID_HWC2_DEVICE_COMPOSITION=1"));
}

TEST(Hwc2DeviceCompositionChoice, reads_the_toggle_file_and_the_environment)
{
    char const* const name = "MIR_ANDROID_HWC2_DEVICE_COMPOSITION";
    auto const old = getenv(name);
    std::string const saved = old ? old : "";
    unsetenv(name);

    char dir_template[] = "/tmp/hwc2-toggle-XXXXXX";
    ASSERT_THAT(mkdtemp(dir_template), NotNull());
    std::string const toggle = std::string{dir_template} + "/hwc2-device-composition";

    /* (no deviceinfo property on a build machine) */
    EXPECT_FALSE(mga::hwc2_device_composition_requested(toggle).on);
    int const fd = open(toggle.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
    ASSERT_THAT(fd, Ge(0));
    close(fd);
    EXPECT_TRUE(mga::hwc2_device_composition_requested(toggle).on);
    setenv(name, "0", 1);
    EXPECT_FALSE(mga::hwc2_device_composition_requested(toggle).on);
    unlink(toggle.c_str());
    setenv(name, "1", 1);
    EXPECT_TRUE(mga::hwc2_device_composition_requested(toggle).on);
    rmdir(dir_template);

    if (old)
        setenv(name, saved.c_str(), 1);
    else
        unsetenv(name);
}

TEST_F(Hwc2DisplayComposition, a_wayland_clients_buffer_on_the_display_lets_the_client_draw_on)
{
    ANativeWindowBuffer anwb{};
    native_handle_t handle{};
    anwb.handle = &handle;
    anwb.width = screen.width.as_int();
    anwb.height = screen.height.as_int();
    int frame_callbacks{0};
    auto const native = std::make_shared<mga::WaylandNativeBuffer>(
        &anwb, [](ANativeWindowBuffer*) {}, [&] { frame_callbacks++; });
    auto const buffer = std::make_shared<mtd::StubBuffer>(native, screen);
    auto list = layer_list({std::make_shared<mtd::StubRenderable>(buffer, geom::Rectangle{{0, 0}, screen})});
    mga::Hwc2DisplayComposition composition{device, display, true};

    composition.prepare(*list, screen);
    EXPECT_THAT(list->native_list()->hwLayers[0].compositionType, Eq(HWC_OVERLAY));
    EXPECT_THAT(device->by_creation()[0].buffer, Eq(&anwb));
    EXPECT_THAT(frame_callbacks, Eq(0)) << "before it is shown";

    if (list->needs_swapbuffers())
        list->setup_fb(fb.buffer);
    close_fence(composition.present(*list));
    for (auto& entry : *list)
        entry.layer.release_buffer();

    EXPECT_THAT(frame_callbacks, Eq(1));
}

TEST_F(Hwc2DisplayComposition, a_wayland_clients_replaced_buffer_keeps_the_release_fence_for_the_client)
{
    ANativeWindowBuffer anwb1{}, anwb2{};
    native_handle_t handle1{}, handle2{};
    anwb1.handle = &handle1;
    anwb2.handle = &handle2;
    auto const native1 = std::make_shared<mga::WaylandNativeBuffer>(&anwb1, [](ANativeWindowBuffer*) {}, [] {});
    auto const native2 = std::make_shared<mga::WaylandNativeBuffer>(&anwb2, [](ANativeWindowBuffer*) {}, [] {});
    auto const buffer1 = std::make_shared<mtd::StubBuffer>(native1, screen);
    auto const buffer2 = std::make_shared<mtd::StubBuffer>(native2, screen);
    mga::Hwc2DisplayComposition composition{device, display, true};

    auto list = layer_list({std::make_shared<mtd::StubRenderable>(buffer1, geom::Rectangle{{0, 0}, screen})});
    close_fence(frame(composition, *list, fb));
    list->update_list({std::make_shared<mtd::StubRenderable>(buffer2, geom::Rectangle{{0, 0}, screen})}, {});
    close_fence(frame(composition, *list, fb));

    auto const fence = native1->take_release_fence();
    EXPECT_TRUE(valid_fd(fence)) << "the first buffer waits for the display";
    EXPECT_THAT(static_cast<int>(native2->take_release_fence()), Lt(0)) << "the second is on screen";
}
