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

#include "src/platforms/android/server/wayland_native_buffer.h"
#include <hardware/gralloc.h>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace mga = mir::graphics::android;
using namespace testing;
using namespace std::chrono_literals;

namespace
{
/* A fence that signals when written to, as sync_wait() polls for input. */
struct TestFence
{
    TestFence()
    {
        int fds[2];
        EXPECT_THAT(pipe2(fds, O_CLOEXEC), Eq(0));
        read_end = fds[0];
        write_end = fds[1];
    }
    ~TestFence()
    {
        if (read_end >= 0)
            close(read_end);
        close(write_end);
    }
    /* the fence fd to give away */
    int take()
    {
        int const fd = read_end;
        read_end = -1;
        return fd;
    }
    void signal()
    {
        char const c{1};
        EXPECT_THAT(write(write_end, &c, 1), Eq(1));
    }

    int read_end;
    int write_end;
};

struct WaylandNativeBuffer : Test
{
    ANativeWindowBuffer anwb{};
    native_handle_t handle{};
    int releases{0};
    ANativeWindowBuffer* released{nullptr};
    int frame_callbacks{0};

    WaylandNativeBuffer()
    {
        anwb.handle = &handle;
    }

    std::unique_ptr<mga::WaylandNativeBuffer> make()
    {
        return std::make_unique<mga::WaylandNativeBuffer>(
            &anwb,
            [this](ANativeWindowBuffer* b) { releases++; released = b; },
            [this] { frame_callbacks++; });
    }
};
}

TEST_F(WaylandNativeBuffer, gives_the_android_buffer)
{
    auto buffer = make();
    EXPECT_THAT(buffer->anwb(), Eq(&anwb));
    EXPECT_THAT(buffer->handle(), Eq(&handle));
}

TEST_F(WaylandNativeBuffer, drops_its_reference_when_destroyed)
{
    auto buffer = make();
    EXPECT_THAT(releases, Eq(0));
    buffer.reset();
    EXPECT_THAT(releases, Eq(1));
    EXPECT_THAT(released, Eq(&anwb));
}

TEST_F(WaylandNativeBuffer, has_no_acquire_fence_even_with_a_release_fence)
{
    auto buffer = make();
    TestFence fence;
    mga::NativeFence fd = fence.take();
    buffer->update_usage(fd, mga::BufferAccess::read);

    EXPECT_THAT(fd, Eq(-1)) << "update_usage() takes the fence";
    EXPECT_THAT(buffer->copy_fence(), Eq(-1));
    EXPECT_THAT(buffer->fence(), Eq(-1));
}

TEST_F(WaylandNativeBuffer, hands_over_the_release_fence_once)
{
    auto buffer = make();
    EXPECT_THAT(static_cast<int>(buffer->take_release_fence()), Lt(0));

    TestFence fence;
    mga::NativeFence fd = fence.take();
    buffer->update_usage(fd, mga::BufferAccess::read);

    auto const taken = buffer->take_release_fence();
    EXPECT_THAT(static_cast<int>(taken), Ge(0));
    EXPECT_THAT(fcntl(taken, F_GETFD), Ne(-1));
    EXPECT_THAT(static_cast<int>(buffer->take_release_fence()), Lt(0));
}

TEST_F(WaylandNativeBuffer, ignores_no_fence)
{
    auto buffer = make();
    mga::NativeFence fd = -1;
    buffer->update_usage(fd, mga::BufferAccess::read);
    EXPECT_THAT(static_cast<int>(buffer->take_release_fence()), Lt(0));
}

TEST_F(WaylandNativeBuffer, tells_the_client_once_that_its_frame_was_shown)
{
    auto buffer = make();
    buffer->consumed();
    buffer->consumed();
    EXPECT_THAT(frame_callbacks, Eq(1));
}

TEST(FenceWaiter, runs_a_callback_once_its_fence_signals)
{
    mga::FenceWaiter waiter{10s};
    TestFence fence;
    std::mutex mutex;
    std::condition_variable done;
    bool ran{false};

    waiter.after(mir::Fd{fence.take()}, [&] { std::lock_guard<std::mutex> lock{mutex}; ran = true; done.notify_all(); });

    {
        std::unique_lock<std::mutex> lock{mutex};
        EXPECT_FALSE(done.wait_for(lock, 100ms, [&] { return ran; })) << "ran before the fence signalled";
    }
    fence.signal();
    std::unique_lock<std::mutex> lock{mutex};
    EXPECT_TRUE(done.wait_for(lock, 5s, [&] { return ran; }));
}

TEST(FenceWaiter, runs_a_callback_without_a_fence_at_once)
{
    mga::FenceWaiter waiter{10s};
    std::mutex mutex;
    std::condition_variable done;
    bool ran{false};

    waiter.after(mir::Fd{mir::Fd::invalid}, [&] { std::lock_guard<std::mutex> lock{mutex}; ran = true; done.notify_all(); });

    std::unique_lock<std::mutex> lock{mutex};
    EXPECT_TRUE(done.wait_for(lock, 5s, [&] { return ran; }));
}

TEST(FenceWaiter, gives_up_on_a_fence_after_its_timeout)
{
    mga::FenceWaiter waiter{50ms};
    TestFence fence;
    std::mutex mutex;
    std::condition_variable done;
    bool ran{false};

    waiter.after(mir::Fd{fence.take()}, [&] { std::lock_guard<std::mutex> lock{mutex}; ran = true; done.notify_all(); });

    std::unique_lock<std::mutex> lock{mutex};
    EXPECT_TRUE(done.wait_for(lock, 5s, [&] { return ran; }));
}

TEST(FenceWaiter, runs_what_is_left_when_destroyed)
{
    std::atomic<int> ran{0};
    TestFence first, second;
    {
        mga::FenceWaiter waiter{10s};
        waiter.after(mir::Fd{first.take()}, [&] { ran++; });
        waiter.after(mir::Fd{second.take()}, [&] { ran++; });
        first.signal();
        /* the waiter may already wait on the second fence: let it go */
        std::this_thread::sleep_for(50ms);
        second.signal();
    }
    EXPECT_THAT(ran.load(), Eq(2));
}

TEST_F(WaylandNativeBuffer, knows_protected_content_by_its_usage)
{
    auto buffer = make();
    anwb.usage = GRALLOC_USAGE_HW_RENDER | GRALLOC_USAGE_HW_TEXTURE;
    EXPECT_FALSE(mga::is_protected(*buffer));
    anwb.usage |= GRALLOC_USAGE_PROTECTED;
    EXPECT_TRUE(mga::is_protected(*buffer));
}
