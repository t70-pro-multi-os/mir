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

#include "wayland_native_buffer.h"

#include <sync/sync.h>
#include <hardware/gralloc.h>

#define MIR_LOG_COMPONENT "android/server"
#include "mir/log.h"

namespace mga = mir::graphics::android;

mga::WaylandNativeBuffer::WaylandNativeBuffer(
    ANativeWindowBuffer* buffer,
    std::function<void(ANativeWindowBuffer*)> release,
    std::function<void()> on_consumed,
    std::shared_ptr<SyncFileOps> const& ops) :
    buffer{buffer},
    release{std::move(release)},
    on_consumed{std::move(on_consumed)},
    release_fence{ops, Fd{Fd::invalid}}
{
}

void mga::WaylandNativeBuffer::consumed()
{
    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock{mutex};
        callback.swap(on_consumed);
    }
    if (callback)
        callback();
}

mga::WaylandNativeBuffer::~WaylandNativeBuffer()
{
    release(buffer);
}

ANativeWindowBuffer* mga::WaylandNativeBuffer::anwb() const
{
    return buffer;
}

buffer_handle_t mga::WaylandNativeBuffer::handle() const
{
    return buffer->handle;
}

mga::NativeFence mga::WaylandNativeBuffer::copy_fence() const
{
    return -1;
}

mga::NativeFence mga::WaylandNativeBuffer::fence() const
{
    return -1;
}

void mga::WaylandNativeBuffer::ensure_available_for(BufferAccess)
{
}

bool mga::WaylandNativeBuffer::ensure_available_for(BufferAccess, std::chrono::milliseconds)
{
    return true;
}

void mga::WaylandNativeBuffer::update_usage(NativeFence& merge_fd, BufferAccess)
{
    std::lock_guard<std::mutex> lock{mutex};
    release_fence.merge_with(merge_fd);
}

void mga::WaylandNativeBuffer::reset_fence()
{
    std::lock_guard<std::mutex> lock{mutex};
    release_fence.reset_fence();
}

void mga::WaylandNativeBuffer::lock_for_gpu()
{
}

void mga::WaylandNativeBuffer::wait_for_unlock_by_gpu()
{
}

mir::Fd mga::WaylandNativeBuffer::take_release_fence()
{
    std::lock_guard<std::mutex> lock{mutex};
    auto const fence = release_fence.copy_native_handle();
    release_fence.reset_fence();
    return Fd{fence};
}

bool mga::is_protected(NativeBuffer const& buffer)
{
    auto const anwb = buffer.anwb();
    return anwb && (anwb->usage & GRALLOC_USAGE_PROTECTED);
}

mga::FenceWaiter::FenceWaiter(std::chrono::milliseconds timeout) :
    timeout{timeout},
    thread{[this] { run(); }}
{
}

mga::FenceWaiter::~FenceWaiter()
{
    {
        std::lock_guard<std::mutex> lock{mutex};
        stopping = true;
    }
    wakeup.notify_all();
    thread.join();
}

void mga::FenceWaiter::after(Fd fence, std::function<void()> callback)
{
    {
        std::lock_guard<std::mutex> lock{mutex};
        queue.push_back(Entry{std::move(fence), std::move(callback)});
    }
    wakeup.notify_one();
}

void mga::FenceWaiter::run()
{
    for (;;)
    {
        Entry entry;
        bool wait{true};
        {
            std::unique_lock<std::mutex> lock{mutex};
            wakeup.wait(lock, [this] { return stopping || !queue.empty(); });
            if (queue.empty())
                return;
            entry = std::move(queue.front());
            queue.pop_front();
            /* when stopping, the rest without waiting */
            wait = !stopping;
        }

        if (wait && entry.fence >= 0 && sync_wait(entry.fence, timeout.count()) < 0)
            mir::log_warning("A display release fence did not signal in %lld ms; releasing the buffer anyway",
                static_cast<long long>(timeout.count()));

        try
        {
            entry.callback();
        }
        catch (std::exception const& error)
        {
            mir::log_warning("Releasing a buffer failed: %s", error.what());
        }
    }
}
