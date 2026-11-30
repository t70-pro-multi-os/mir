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

#ifndef MIR_GRAPHICS_ANDROID_WAYLAND_NATIVE_BUFFER_H_
#define MIR_GRAPHICS_ANDROID_WAYLAND_NATIVE_BUFFER_H_

#include "native_buffer.h"
#include "sync_fence.h"
#include "mir/fd.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace mir
{
namespace graphics
{
namespace android
{

/*
 * The Android buffer behind a Wayland client's android_wlegl buffer, which
 * libhybris allocated in this process, so that HWC2 can scan the client's
 * frames out (EGL_HYBRIS_WL_acquire_native_buffer).
 *
 * The client waits for its rendering before it attaches a buffer, so there
 * is no acquire fence. The display's release fences are gathered for
 * releasing the wl_buffer to the client only once the display no longer
 * reads it.
 */
class WaylandNativeBuffer : public NativeBuffer
{
public:
    /* Takes the reference that acquiring the buffer gave; release drops it. */
    WaylandNativeBuffer(
        ANativeWindowBuffer* buffer,
        std::function<void(ANativeWindowBuffer*)> release,
        std::function<void()> on_consumed,
        std::shared_ptr<SyncFileOps> const& ops = std::make_shared<RealSyncFileOps>());
    ~WaylandNativeBuffer();

    /* The compositor showed the buffer, by GL or on the display: once, the
     * client hears it may draw its next frame (its frame callbacks). */
    void consumed();

    ANativeWindowBuffer* anwb() const override;
    buffer_handle_t handle() const override;
    /* -1: never the release fences, which must not hold up showing it again */
    NativeFence copy_fence() const override;
    NativeFence fence() const override;

    void ensure_available_for(BufferAccess) override;
    bool ensure_available_for(BufferAccess, std::chrono::milliseconds) override;
    void update_usage(NativeFence& merge_fd, BufferAccess) override;
    void reset_fence() override;
    void lock_for_gpu() override;
    void wait_for_unlock_by_gpu() override;

    /* The release fences gathered so far, merged, or an invalid Fd. */
    Fd take_release_fence();

private:
    WaylandNativeBuffer(WaylandNativeBuffer const&) = delete;
    WaylandNativeBuffer& operator=(WaylandNativeBuffer const&) = delete;

    ANativeWindowBuffer* const buffer;
    std::function<void(ANativeWindowBuffer*)> const release;
    std::mutex mutable mutex;
    std::function<void()> on_consumed;
    SyncFence release_fence;
};

/* Whether the buffer holds protected content (GRALLOC_USAGE_PROTECTED, as
 * its producer declared it): the GPU must not read it. */
bool is_protected(NativeBuffer const& buffer);

/* Runs each callback once its fence has signalled (or after a timeout),
 * in turn, on a thread of its own. */
class FenceWaiter
{
public:
    explicit FenceWaiter(std::chrono::milliseconds timeout = std::chrono::seconds{1});
    ~FenceWaiter();

    void after(Fd fence, std::function<void()> callback);

private:
    FenceWaiter(FenceWaiter const&) = delete;
    FenceWaiter& operator=(FenceWaiter const&) = delete;

    struct Entry
    {
        Fd fence;
        std::function<void()> callback;
    };

    void run();

    std::chrono::milliseconds const timeout;
    std::mutex mutex;
    std::condition_variable wakeup;
    std::deque<Entry> queue;
    bool stopping{false};
    std::thread thread;
};

}
}
}

#endif /* MIR_GRAPHICS_ANDROID_WAYLAND_NATIVE_BUFFER_H_ */
